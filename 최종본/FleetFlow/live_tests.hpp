#pragma once
#include "live.hpp"
#include <fstream>

// 같은 난수·작업·입력 순서에서 틱 계산 시간을 측정해 성능 변경 전후를 비교한다.
inline void liveBenchmark(const std::string& output) {
    std::vector<double> timings;
    Warehouse w;
    LiveSimulation sim(w,42);
    for(int i=0;i<12;++i)
        w.receive("B"+std::to_string(i),{std::string{char('A'+i%4),char('1'+i%4)},i/4+1});
    for(int batch=0;batch<2;++batch) {
        sim.begin();
        for(int t=0;sim.running() && t<4000;++t) {
            if(t%25==0) sim.movePerson({0,(t/25)%2? -1:1});
            auto start=std::chrono::steady_clock::now();
            sim.tick();
            timings.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        }
        require(!sim.running(),"benchmark completion timeout");
        if(batch==0) for(int i=0;i<12;++i) w.ship("B"+std::to_string(i));
    }
    double total=0; for(double t:timings) total+=t;
    std::sort(timings.begin(),timings.end());
    std::ofstream report(output);
    report << "ticks=" << timings.size() << " replans=" << sim.replans
        << " total_ms=" << total << " mean_ms=" << total/timings.size()
        << " p95_ms=" << timings[timings.size()*95/100] << " max_ms=" << timings.back() << '\n';
}

// 매 틱 전후를 독립 비교해 경로 탐색 구현과 별개로 충돌/재고 보존을 검증한다.
inline void liveSelfTest() {
    std::ofstream report("live-test-progress.txt");
    // 불량 로봇이 도크를 거치지 않고 검수장 출구를 통해 다음 물품을 집는다.
    {
        Warehouse w; std::vector<InboundRequest> stock;
        for(int n=0;n<12;++n) stock.push_back({"DIRECT_"+std::to_string(n),
            {std::string{'A',char('1'+n/5)},n%5+1},"TEMP-1"});
        w.initializeInventory(stock);
        fleetflow::OutboundManager manager; manager.createRequest(w,"TEMP-1",4);
        LiveSimulation sim(w,17); sim.begin();
        std::map<std::string,int> retryRobots;
        std::set<std::string> exited,pickedRetry;
        for(int t=0;sim.running() && t<4000;++t) {
            const auto oldSize=w.queue().size();
            sim.tick(); const auto frame=sim.snapshot();
            for(std::size_t j=oldSize;j<w.queue().size();++j) {
                const int robot=frame.jobProgress[j].robotId-1;
                require(frame.robots[robot].position==Position{25,25},"replacement not assigned at inspection failure");
                retryRobots.emplace(w.queue()[j].itemId,robot);
            }
            for(const auto& entry:retryRobots) if(!pickedRetry.count(entry.first)) {
                const auto& robot=frame.robots[entry.second];
                require(robot.position!=robot.home,"rejected robot returned to dock before replacement pickup");
                if(robot.position==facilityExit(1)) exited.insert(entry.first);
                if(robot.carrying && *robot.carrying==entry.first) {
                    require(exited.count(entry.first)!=0,"replacement skipped inspection exit");
                    pickedRetry.insert(entry.first);
                }
            }
        }
        require(!sim.running() && !retryRobots.empty() && pickedRetry.size()==retryRobots.size(),"direct replacement not exercised or stalled");
        require(w.shipments()==4 && w.count()+w.shipments()+sim.rejected.size()==12,"direct replacement under/over shipped or lost stock");
    }
    // 같은 품목을 실제 먼저 집은 로봇이 가장 안쪽 목적지를 확보해야 한다.
    {
        Warehouse w; LiveSimulation sim(w,17);
        for(int i=0;i<4;++i) w.receive("PICK_ORDER_"+std::to_string(i),{"A1",i+1},"TEMP-1");
        sim.begin(); std::map<std::string,Storage> locked;
        bool reordered=false, reused=false;
        for(int t=0;sim.running() && t<2000;++t) {
            const auto before=sim.snapshot(); const auto jobsBefore=w.queue();
            const auto rejectedBefore=sim.rejected.size();
            sim.tick(); const auto after=sim.snapshot();
            for(std::size_t r=0;r<after.robots.size();++r) {
                const auto& cargo=after.robots[r].carrying;
                if(!cargo || cargo==before.robots[r].carrying || locked.count(*cargo)) continue;
                int expectedSlot=6;
                for(const auto& job:jobsBefore) if(!locked.count(job.itemId)) expectedSlot=std::min(expectedSlot,job.storage.slot);
                const auto found=std::find_if(w.queue().begin(),w.queue().end(),[&](const Job& job){return job.itemId==*cargo;});
                require(found!=w.queue().end() && found->storage.slot==expectedSlot,"first pickup did not receive innermost slot");
                locked.emplace(*cargo,found->storage);
                if(locked.size()==1) reordered=*cargo!="PICK_ORDER_0";
            }
            for(const auto& job:w.queue()) if(locked.count(job.itemId)) {
                if(!(job.storage==locked.at(job.itemId))) {
                    require(sim.rejected.size()>rejectedBefore,"picked destination changed without rejection");
                    require(job.storage.slot<locked.at(job.itemId).slot,"rejection moved cargo outward");
                    locked[job.itemId]=job.storage; reused=true;
                }
            }
            if(sim.rejected.size()>rejectedBefore) {
                std::set<int> reserved;
                for(std::size_t j=0;j<w.queue().size();++j)
                    if(after.jobProgress[j].status!=JobStatus::Completed)
                        require(reserved.insert(w.queue()[j].storage.slot).second,"rejection duplicated active reservation");
                for(const auto& entry:after.items)
                    require(reserved.insert(entry.second.storage.slot).second,"reassigned occupied slot");
                if(!reserved.empty()) require(*reserved.begin()==1,"rejected inner slot was skipped");
            }
        }
        require(!sim.running() && locked.size()==4 && reordered,"pickup ordering regression did not exercise reversed pickup order");
        require(!sim.rejected.empty() && reused,"rejection did not exercise picked cargo slot reuse");
        require(w.snapshot().items.size()+sim.rejected.size()==4,"rejection lost or duplicated cargo");
        std::set<Position> occupied;
        for(const auto& entry:w.snapshot().items) {
            require(entry.second.storage==locked.at(entry.first),"robot delivered to stale reserved destination");
            require(occupied.insert(accessPoint(entry.second.storage)).second,"pickup assignment duplicated a slot");
        }
    }
    // 후보가 실제 사거리/선반 아래 모서리에 정렬되고 네 칸 모두 통로인지 검증한다.
    Grid layout;
    const auto sites=layout.obstacleSites();
    require(sites.size()==16,"junction/corner site count");
    for(Position p:sites) {
        require((p.x==8 || p.x==15 || p.x==22 || p.x==29)
            && (p.y==5 || p.y==10 || p.y==15 || p.y==20),"misaligned obstacle site");
        for(Position cell:FixedObstacle{p,1}.cells()) require(layout.walkable(cell),"site covers shelf");
        require(!layout.walkable({p.x-1,p.y-1}) && !layout.walkable({p.x+2,p.y-1}),
            "site is not between shelf corners");
    }
    // 한 번에 네 건을 실행하면 네 로봇 모두 첫 틱부터 각자 경로를 진행한다.
    {
        Warehouse simultaneous;
        LiveSimulation sim(simultaneous,17);
        for(int i=0;i<4;++i)
            simultaneous.receive("START"+std::to_string(i),{std::string{char('A'+i),char('1'+i)},1});
        const auto before=sim.snapshot();
        for(const auto& activity:sim.robotActivities()) require(activity.label=="도크 대기","idle robot status incorrect");
        sim.begin(); sim.tick();
        const auto after=sim.snapshot();
        for(std::size_t i=0;i<after.robots.size();++i)
            require(after.robots[i].position!=before.robots[i].position,"all robots did not start on the first tick");
        for(const auto& activity:sim.robotActivities()) require(!activity.waiting && activity.label=="입고 대기열 이동","moving robot incorrectly marked waiting");
    }
    // 입고 예제 후 출고: 앞칸의 일시 점유를 영구 대기로 잡던 교착 재현 조건.
    {
        Warehouse w; LiveSimulation sim(w,9);
        for(int i=0;i<15;++i) w.receive("BOX_"+std::to_string(i+1),
            {std::string{char('A'+i%5),'1'},i/5+1},"TEMP-"+std::to_string(i%5+1));
        for(int batch=0;batch<2;++batch) {
            if(batch) { const auto items=w.snapshot().items; for(const auto& item:items) w.ship(item.first); }
            sim.begin(); int unchanged=0;
            for(int t=0;sim.running() && t<2000;++t) {
                const auto before=sim.snapshot(); sim.tick(); const auto after=sim.snapshot();
                bool progressed=before.inspected!=after.inspected || before.completedJobs!=after.completedJobs;
                for(std::size_t i=0;i<after.robots.size();++i) {
                    progressed|=before.robots[i].position!=after.robots[i].position
                        || before.robots[i].carrying!=after.robots[i].carrying;
                    require(!forkliftContains(sim.moving,after.robots[i].position),"queue recovery hit forklift");
                    for(std::size_t j=0;j<i;++j) {
                        require(after.robots[i].position!=after.robots[j].position,"queue recovery vertex collision");
                        require(!(before.robots[i].position==after.robots[j].position
                            && before.robots[j].position==after.robots[i].position),"queue recovery swap collision");
                    }
                }
                unchanged=progressed?0:unchanged+1;
                require(unchanged<100,"all robots deadlocked behind temporarily occupied queue target");
            }
            require(!sim.running(),"queue recovery batch did not finish");
            for(const auto& robot:sim.snapshot().robots)
                require(robot.position==robot.home && !robot.carrying,"queue recovery did not return home");
        }
    }
    for(unsigned seed: {7u,42u,2026u}) {
        Warehouse w;
        LiveSimulation sim(w,seed);
        bool sawFixed=false,sawCooldown=false,sawMotion=false;
        bool sawInspectionStatus=false,sawReturnStatus=false,sawQueueStatus=false;
        int batches=0;
        std::array<std::deque<int>,3> arrivalOrder;
        std::array<int,3> admissions{};
        for(int i=0;i<12;++i)
            w.receive("L"+std::to_string(i),{std::string{char('A'+i%4),char('1'+i%4)},i/4+1});
        sim.begin();
        require(w.count()==0,"live inventory committed before ticks");
        auto advance=[&] {
            const auto before=sim.snapshot();
            const auto oldMover=sim.moving;
            auto oldFixed=sim.fixed;
            sim.tick();
            const auto after=sim.snapshot();
            const auto activities=sim.robotActivities();
            require(activities.size()==after.robots.size(),"robot status count mismatch");
            for(std::size_t i=0;i<activities.size();++i) {
                const auto& activity=activities[i];
                require(!activity.label.empty() && !activity.detail.empty(),"empty robot status");
                if(before.robots[i].position!=after.robots[i].position)
                    require(!activity.waiting,"moving robot shown as stopped");
                if(activity.label=="검수 중") {
                    require(after.robots[i].position==Position{25,25},"inspection status outside inspection station");
                    sawInspectionStatus=true;
                }
                if(activity.label=="도크 복귀 중") sawReturnStatus=true;
                if(activity.label.find("순번 대기")!=std::string::npos) sawQueueStatus=true;
            }
            const auto routes=sim.remainingPaths();
            require(routes.size()==after.robots.size(),"route overlay robot count mismatch");
            for(std::size_t robot=0;robot<routes.size();++robot) if(!routes[robot].empty()) {
                require(routes[robot].front()==after.robots[robot].position,"route overlay did not start at robot");
                for(std::size_t step=1;step<routes[robot].size();++step)
                    require(distance(routes[robot][step-1],routes[robot][step])==1,"route overlay skipped a grid cell");
            }
            require(sim.waitingReason!="Queue tail reserved; waiting for it to advance.",
                "robot stopped because a future queue tail was reserved");
            if(oldFixed.empty() && !sim.fixed.empty()) ++batches;
            sawFixed |= !sim.fixed.empty();
            sawCooldown |= sawFixed && sim.fixed.empty();
            sawMotion |= sim.moving!=oldMover;
            require(sim.fixed.size()<=3,"too many fixed obstacles");
            std::set<Position> occupied;
            for(const auto& o:sim.fixed)
                require(std::find(sites.begin(),sites.end(),o.position)!=sites.end(),
                    "obstacle spawned outside junction/corner sites");
            // 구현의 contains()와 별개로 네 칸을 펼쳐 생성 범위/겹침을 검사한다.
            for(const auto& o:sim.fixed) for(int dy=0;dy<2;++dy) for(int dx=0;dx<2;++dx) {
                Position p{o.position.x+dx,o.position.y+dy};
                require(o.remaining>0 && p.y<=22 && Grid().walkable(p),"invalid fixed obstacle footprint");
                require(p!=sim.person && !forkliftContains(sim.moving,p),"obstacle overlap");
                require(occupied.insert(p).second,"fixed footprints overlap");
                for(const auto& r:before.robots) require(p!=r.position,"spawn covered robot");
            }
            require(occupied.size()==4*sim.fixed.size(),"fixed obstacle must occupy four cells");
            for(std::size_t i=0;i<after.robots.size();++i) {
                auto p=after.robots[i].position, old=before.robots[i].position;
                for(int z=0;z<3;++z) {
                    if(p==waitingBay(z,4) && old!=p) arrivalOrder[z].push_back(after.robots[i].id);
                    if(old.y==22 && p==Position{facilityGateLeft(z),23}) {
                        require(!arrivalOrder[z].empty() && arrivalOrder[z].front()==after.robots[i].id,
                            "facility admission violated physical arrival FIFO");
                        arrivalOrder[z].pop_front(); ++admissions[z];
                    }
                }
                require(facilityDirectionAllowed(old,p),"robot traversed a gate backwards");
                if(queueZone(old)>=0 && old!=p)
                    require(p==Position{old.x+1,old.y},"robot left queue sideways or overtook");
                require(Grid().walkable(p) && distance(old,p)<=1,"invalid robot move");
                require(p!=sim.person && !forkliftContains(sim.moving,p),"robot hit actor");
                require(!(forkliftContains(sim.moving,old) && forkliftContains(oldMover,p)),"robot crossed moving obstacle");
                require(!occupied.count(p),"robot hit fixed obstacle footprint");
                for(std::size_t j=0;j<i;++j) {
                    require(p!=after.robots[j].position,"live vertex collision");
                    require(!(p==before.robots[j].position && old==after.robots[j].position),"live swap collision");
                    int zone=facility(p);
                    require(zone<0 || (zone!=facility(after.robots[j].position) && zone!=facility(before.robots[j].position)),"live facility overlap");
                    zone=facility(after.robots[j].position);
                    require(zone<0 || zone!=facility(old),"live facility exit overlap");
                }
            }
        };
        auto finish=[&] {
            int t=0;
            while(sim.running() && t++<3000) {
                // 실행 중 실제 사람 입력을 반복해 기존 경로가 무효화되는 상황을 만든다.
                if(t==45) sim.movePerson({0,1});
                if(t==90) sim.movePerson({0,-1});
                advance();
                if(t%200==0) report<<"progress seed="<<seed<<" t="<<t<<sim.trafficState()<<std::endl;
            }
            require(!sim.running(),"live completion timed out seed="+std::to_string(seed));
        };
        finish();
        const auto inboundProgress=sim.snapshot().jobProgress;
        const auto inboundRejected=std::count_if(inboundProgress.begin(),inboundProgress.end(),
            [](const JobProgress& progress){ return progress.inspected && !progress.inspectionPassed; });
        require(w.count()==12-inboundRejected,"live inbound rejection accounting");
        std::vector<std::string> outboundIds;
        for(const auto& entry:w.snapshot().items) outboundIds.push_back(entry.first);
        for(const auto& id:outboundIds) w.ship(id);
        sim.begin(); finish();
        const auto outboundProgress=sim.snapshot().jobProgress;
        const auto outboundRejected=std::count_if(outboundProgress.begin(),outboundProgress.end(),
            [](const JobProgress& progress){ return progress.inspected && !progress.inspectionPassed; });
        require(w.count()==0 && w.shipments()==int(outboundIds.size()-outboundRejected)
            && w.inspections()==int(12+outboundIds.size()),"live inbound/outbound inspection accounting");
        require(sim.rejected.size()==inboundRejected+outboundRejected,"rejected items were not left at inspection");
        require(sawInspectionStatus && sawReturnStatus && sawQueueStatus,"missing inspection, return or queue status");
        for(const auto& activity:sim.robotActivities()) require(activity.label=="도크 대기" && !activity.waiting,"finished robot retained stale waiting status");
        for(int z=0;z<3;++z) {
            const std::array<int,3> expectedAdmissions{12,int(12+outboundIds.size()),int(outboundIds.size()-outboundRejected)};
            require(admissions[z]==expectedAdmissions[z],"missing FIFO admissions");
            require(arrivalOrder[z].empty(),"queue did not drain");
        }
        require(sawFixed && sawCooldown && sawMotion && batches>=2,"obstacle lifecycle missing");
        for(const auto& r:sim.snapshot().robots) require(r.position==r.home && !r.carrying,"live return home");
        require(!sim.movePerson({2,0}),"person teleported");
        // 벽과 로봇을 향한 입력은 거절되고 사람 위치도 유지된다.
        sim.person={1,1}; require(!sim.movePerson({-1,0}),"person entered wall");
        sim.person={2,22}; require(!sim.movePerson({0,1}),"person entered protected facility");
        report << "seed=" << seed << " passed; ticks=" << sim.ticks << "; replans=" << sim.replans << '\n' << std::flush;
    }
    std::mt19937 inspectionRandom(2026); int failures=0;
    for(int sample=0;sample<10000;++sample) failures+=inspectionFails(inspectionRandom)?1:0;
    require(failures>=500 && failures<=1100,"inspection failure rate is not low and near 8 percent");
    // 사람 때문에 목표가 차단되면 기다린 뒤, 사람이 비켜 주면 동일 작업을 완료한다.
    Warehouse blocked;
    LiveSimulation sim(blocked,123);
    sim.person=accessPoint({"A1",1});
    blocked.receive("WAIT",{"A1",1}); sim.begin(); sim.tick();
    for(int t=0;t<100;++t) sim.tick();
    require(blocked.count()==0,"blocked goal did not mutate inventory while waiting");
    require(sim.movePerson({0,1}),"person could not release goal");
    for(int t=0;t<1200 && sim.running();++t) sim.tick();
    require(!sim.running() && blocked.count()==1,"blocked job did not resume");
    // 직접 통로가 막혔을 때 단순 대기 대신 더 짧은 우회 경로를 선택하는지 검사한다.
    Reservations blockedRoad(40);
    FixedObstacle square{{2,5},30};
    for(int t=0;t<30;++t) for(Position p:square.cells()) blockedRoad.block(p,p,t);
    Grid openRoad; openRoad.walls.clear();
    Job detour{JobType::Inbound,"DETOUR",{4,6},{4,6},{"A1",1},{{{4,6},Action::Pick}}};
    Path route=Planner::find(openRoad,Robot(1,{1,6}),detour,blockedRoad,{});
    bool wentAround=false;
    for(const auto& step:route) {
        require(!square.contains(step.position),"route entered 2x2 blocked road");
        wentAround |= step.position.y!=6;
    }
    require(wentAround && route.size()<30,"robot failed to choose short detour");
    // 사람은 고정 장애물과 2×2 지게차의 네 칸 각각으로 진입할 수 없다.
    Warehouse actorWarehouse;
    LiveSimulation actors(actorWarehouse,99);
    actors.fixed={{{8,5},100}};
    for(Position start:std::array<Position,4>{{{7,5},{10,5},{7,6},{10,6}}}) {
        actors.person=start;
        require(!actors.movePerson({start.x==7?1:-1,0}) && actors.person==start,"person entered 2x2 footprint");
    }
    actors.person={20,20};
    for(int t=0;t<30;++t) {
        actors.tick();
        for(Position cell:forkliftCells(actors.moving)) {
            require(Grid().walkable(cell),"2x2 forklift left the walkable aisle");
            require(!actors.fixed.front().contains(cell),"2x2 forklift entered fixed obstacle");
        }
    }
    actors.fixed.clear(); actors.moving={8,5};
    for(Position start:std::array<Position,4>{{{7,5},{10,5},{7,6},{10,6}}}) {
        actors.person=start;
        require(!actors.movePerson({start.x==7?1:-1,0}) && actors.person==start,"person entered 2x2 forklift");
    }
    // 한 줄 왕복이 아니라 네 개의 가로 통로와 양쪽 세로 통로를 순환한다.
    Warehouse roamingWarehouse;
    LiveSimulation roaming(roamingWarehouse,31415);
    roaming.person={20,20};
    std::set<int> forkliftRows;
    int minForkliftX=100,maxForkliftX=-1;
    for(int t=0;t<1400;++t) {
        roaming.tick(); forkliftRows.insert(roaming.moving.y);
        minForkliftX=std::min(minForkliftX,roaming.moving.x); maxForkliftX=std::max(maxForkliftX,roaming.moving.x);
        for(Position cell:forkliftCells(roaming.moving))
            require(Grid().walkable(cell),"free-roaming forklift footprint hit a wall");
    }
    require(forkliftRows.count(5) && forkliftRows.count(10) && forkliftRows.count(15) && forkliftRows.count(20)
        && minForkliftX==1 && maxForkliftX==36,"forklift did not roam through the warehouse aisles");
    std::cout << "All live obstacle tests passed.\n";
}
