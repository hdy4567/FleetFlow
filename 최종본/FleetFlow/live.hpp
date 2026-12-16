#pragma once
#include "engine.hpp"
#include "outbound.hpp"
#include <random>

inline constexpr double inspectionFailureRate=0.08;
inline bool inspectionFails(std::mt19937& random) {
    return std::bernoulli_distribution(inspectionFailureRate)(random);
}

struct RejectedItem {
    std::string itemId,sku;
    JobType type=JobType::Inbound;
};

struct RobotActivity {
    std::string label="도크 대기", detail="작업 배정 대기";
    bool waiting=false;
};

// moving은 지게차 2×2 영역의 왼쪽 위 칸이다.
inline std::array<Position,4> forkliftCells(Position moving) {
    return {{{moving.x,moving.y},{moving.x+1,moving.y},{moving.x,moving.y+1},{moving.x+1,moving.y+1}}};
}
inline bool forkliftContains(Position moving,Position cell) {
    const auto cells=forkliftCells(moving);
    return std::find(cells.begin(),cells.end(),cell)!=cells.end();
}
#include <numeric>

// 장애물 시간은 화면 프레임이 아닌 시뮬레이션 틱 기준이다(1배속: 1틱=0.12초).
struct FixedObstacle {
    Position position; // 2×2 영역의 왼쪽 위 칸.
    int remaining;
    static constexpr int size = 2;
    // 생성 검사와 시간별 예약에 동일한 네 칸을 사용한다.
    std::array<Position,4> cells() const {
        return {{{position.x,position.y}, {position.x+1,position.y},
                 {position.x,position.y+1}, {position.x+1,position.y+1}}};
    }
    bool contains(Position p) const {
        return p.x>=position.x && p.x<position.x+size
            && p.y>=position.y && p.y<position.y+size;
    }
};

// 매 틱 현재 상태를 실행하며, 장애물 생성/사람 이동 시 남은 서비스만 재계획한다.
class LiveSimulation {
    Warehouse& warehouse;
    std::mt19937 random;
    std::vector<Job> jobs;
    std::vector<int> phases;
    std::vector<Path> paths;
    std::vector<bool> started;
    std::vector<bool> picked;
    std::vector<int> pickupOrder;
    int pickupSerial=0;
    std::set<std::string> releasedSkus;
    std::vector<JobProgress> jobProgress;
    std::vector<std::size_t> pathCursors;
    // 표시용 정보만 기록하며 이동 우선순위나 경로에는 관여하지 않는다.
    std::array<std::string,4> robotBlocks;
    std::array<bool,4> routeUnavailable{}, movedThisTick{};
    std::size_t completed = 0;
    bool dirty = true, active = false;
    int patrolClock = 0, cooldown = 35, retryAt = 0;
    std::array<std::vector<std::size_t>,3> facilityQueues;
    std::array<int,3> facilityOwners{{-1,-1,-1}};
    int queuedZone(std::size_t i) const {
        if(phases[i]>=int(jobs[i].stops.size()) || jobs[i].stops[phases[i]].action!=Action::Queue) return -1;
        return queueZone(jobs[i].stops[phases[i]].position);
    }
    bool returning(std::size_t i) const {
        return phases[i]<int(jobs[i].stops.size()) && jobs[i].stops[phases[i]].action==Action::Charge;
    }
    int queueRank(int zone,std::size_t i) const {
        const auto& q=facilityQueues[zone];
        auto it=std::find(q.begin(),q.end(),i);
        return it==q.end()?0:int(it-q.begin())+1;
    }
    auto priorityKey(std::size_t i) const {
        const bool owner=std::find(facilityOwners.begin(),facilityOwners.end(),int(i))!=facilityOwners.end();
        const int zone=queuedZone(i);
        const int rank=zone>=0?queueRank(zone,i):0;
        return std::make_tuple(!owner,!returning(i),zone<0,zone,rank?rank:1000,i);
    }
    Position queueTarget(int zone,std::size_t i) const {
        int rank=queueRank(zone,i);
        return waitingBay(zone,rank?rank:4);
    }
    // 직선거리가 아니라 벽과 단방향 대기 차선을 반영한 실제 이동 칸 수를 계산한다.
    int routeDistance(Position start,Position goal) const {
        Grid routeGrid=warehouse.grid;
        routeGrid.queueFlow=true;
        std::queue<std::pair<Position,int>> open;
        std::set<Position> visited;
        open.push({start,0}); visited.insert(start);
        const std::array<Position,4> moves{{{1,0},{-1,0},{0,1},{0,-1}}};
        while(!open.empty()) {
            auto [p,d]=open.front(); open.pop();
            if(p==goal) return d;
            for(Position delta:moves) {
                Position next{p.x+delta.x,p.y+delta.y};
                if(!routeGrid.walkable(next) || !routeGrid.allowsMove(p,next) || visited.count(next)) continue;
                visited.insert(next); open.push({next,d+1});
            }
        }
        return 1000000;
    }

    // 시설 작업이 준비된 순간 대기 순번을 확정한다. 같은 틱에 준비된 로봇은
    // 실제 대기열 꼬리까지의 최단 이동거리 순으로 배치해 단일 차선에서 추월하지 않는다.
    void updateQueues() {
        std::array<std::vector<std::size_t>,3> newcomers;
        for(std::size_t i=0;i<warehouse.robots.size();++i) {
            int z=queuedZone(i);
            if(z>=0 && !queueRank(z,i)) newcomers[z].push_back(i);
        }
        for(int z=0;z<3;++z) {
            auto& incoming=newcomers[z];
            std::stable_sort(incoming.begin(),incoming.end(),[&](std::size_t a,std::size_t b) {
                return routeDistance(warehouse.robots[a].position,waitingBay(z,4))
                    < routeDistance(warehouse.robots[b].position,waitingBay(z,4));
            });
            if(!incoming.empty()) {
                facilityQueues[z].insert(facilityQueues[z].end(),incoming.begin(),incoming.end());
                dirty=true;
            }
            // 장애물 때문에 예상 순서가 바뀌면 4번 칸에 실제로 먼저 도착한 로봇이 선두다.
            // 줄 안에서는 x가 큰 로봇이 앞이며, 아직 줄 밖인 로봇끼리는 기존 순서를 유지한다.
            auto& physicalQueue=facilityQueues[z];
            std::stable_sort(physicalQueue.begin(),physicalQueue.end(),[&](std::size_t a,std::size_t b) {
                const bool insideA=queueZone(warehouse.robots[a].position)==z;
                const bool insideB=queueZone(warehouse.robots[b].position)==z;
                if(insideA!=insideB) return insideA;
                if(insideA && warehouse.robots[a].position.x!=warehouse.robots[b].position.x)
                    return warehouse.robots[a].position.x>warehouse.robots[b].position.x;
                return false;
            });
        }
        for(int z=0;z<3;++z) {
            auto& q=facilityQueues[z];
            if(facilityOwners[z]>=0 || q.empty()) continue;
            std::size_t i=q.front();
            if(warehouse.robots[i].position!=waitingBay(z,1)) continue;
            bool occupied=false;
            for(const auto& r:warehouse.robots) occupied|=facility(r.position)==z;
            if(occupied) continue;
            facilityOwners[z]=int(i); q.erase(q.begin()); ++phases[i]; dirty=true;
        }
    }

    // 지게차가 창고 전체의 넓은 통로를 순환하도록 인접한 2×2 유효 좌표를 만든다.
    static const std::vector<Position>& patrolRoute() {
        static const std::vector<Position> route=[] {
            const std::array<Position,9> corners{{{1,5},{36,5},{36,10},{1,10},{1,15},
                                                  {36,15},{36,20},{1,20},{1,5}}};
            std::vector<Position> result{corners.front()};
            for(std::size_t i=1;i<corners.size();++i) {
                Position p=result.back();
                while(p!=corners[i]) {
                    if(p.x<corners[i].x) ++p.x; else if(p.x>corners[i].x) --p.x;
                    else if(p.y<corners[i].y) ++p.y; else --p.y;
                    result.push_back(p);
                }
            }
            if(result.size()>1 && result.back()==result.front()) result.pop_back();
            return result;
        }();
        return route;
    }
    static Position patrolAt(int time) {
        const auto& route=patrolRoute();
        return route[(time/4)%route.size()];
    }
    bool robotAt(Position p) const {
        for (const auto& r : warehouse.robots) if (r.position == p) return true;
        return false;
    }
    bool fixedAt(Position p) const {
        for (const auto& o : fixed) if (o.contains(p)) return true;
        return false;
    }

    // 사거리/선반 모서리 후보 중 비어 있는 곳에만 무작위로 1~3개를 생성한다.
    void spawn() {
        std::vector<Position> candidates;
        for(Position site:warehouse.grid.obstacleSites()) {
            FixedObstacle candidate{site,0};
            bool available=true;
            for(Position p:candidate.cells()) {
                if(p.y>22 || !warehouse.grid.walkable(p) || robotAt(p) || p==person || forkliftContains(moving,p))
                    available=false;
                // 현재 및 후속 작업 지점 자체를 장애물로 덮으면 우회할 수 없고 만료까지 정지한다.
                for(const auto& route:jobs) for(const auto& stop:route.stops)
                    if(stop.position==p) available=false;
            }
            if(available) candidates.push_back(candidate.position);
        }
        std::shuffle(candidates.begin(), candidates.end(), random);
        const int count = std::uniform_int_distribution<int>(1,3)(random);
        const int lifetime = std::uniform_int_distribution<int>(50,80)(random);
        // 왼쪽 위 좌표가 달라도 영역이 겹칠 수 있으므로 이미 선택된 네 칸과 비교한다.
        for(Position p:candidates) {
            FixedObstacle candidate{p,lifetime};
            bool overlaps=false;
            for(Position cell:candidate.cells()) if(fixedAt(cell)) overlaps=true;
            if(!overlaps) fixed.push_back(candidate);
            if(static_cast<int>(fixed.size())==count) break;
        }
        dirty = true;
    }

    // 만료/생성은 로봇 이동 전에 처리한다. 쿨타임 동안은 고정 장애물이 0개다.
    void updateFixed() {
        if (!fixed.empty()) {
            for (auto& o : fixed) --o.remaining;
            fixed.erase(std::remove_if(fixed.begin(), fixed.end(),
                [](const FixedObstacle& o) { return o.remaining <= 0; }), fixed.end());
            if (fixed.empty()) {
                cooldown = std::uniform_int_distribution<int>(35,60)(random);
                dirty = true;
            }
        } else if (--cooldown <= 0) spawn();
    }

    // 2×2 지게차가 고정 장애물/사람을 만나면 그 틱은 대기한다. 계획에도 같은 예측을 쓴다.
    int nextPatrolClock(int clock, int future) const {
        Position next = patrolAt(clock + 1);
        for(Position cell:forkliftCells(next)) {
            if(cell==person || !warehouse.grid.walkable(cell)) return clock;
            for(const auto& o:fixed) if(o.remaining>future && o.contains(cell)) return clock;
        }
        return clock + 1;
    }

    // 사람은 다음 입력 전까지 정지한다고 가정한다. 움직이면 기존 경로를 폐기한다.
    bool plan() {
        routeUnavailable.fill(false);
        // 한 물건의 서비스 구간만 계획하므로 전체 예약 건수만큼 시간을 늘릴 필요가 없다.
        const int horizon = 180;
        bool blockedRoute=false;
        // 장애물 예측을 공통 예약표에 넣고 로봇 경로를 우선순위대로 추가한다.
        Reservations base(horizon);
        int predictedClock = patrolClock;
        for (int t=0; t<horizon; ++t) {
            base.block(person,person,t);
            int next=nextPatrolClock(predictedClock,t);
            const auto oldForklift=forkliftCells(patrolAt(predictedClock));
            const auto newForklift=forkliftCells(patrolAt(next));
            for(std::size_t cell=0;cell<oldForklift.size();++cell)
                base.block(oldForklift[cell],newForklift[cell],t);
            predictedClock=next;
            for (const auto& o:fixed) if(t<o.remaining)
                for(Position p:o.cells()) base.block(p,p,t);
        }
        std::vector<Path> proposed(warehouse.robots.size());
        std::array<bool,4> hold{};
        for(std::size_t i=0;i<warehouse.robots.size();++i) {
            int z=queuedZone(i);
            hold[i]=phases[i]==int(jobs[i].stops.size())
                && warehouse.robots[i].position==warehouse.robots[i].home;
            if(z>=0) {
                Position target=queueTarget(z,i);
                hold[i]=warehouse.robots[i].position==target;
                // 앞자리가 현재 점유돼 있어도 곧 비워질 수 있다. 시간 예약으로 판단한다.
            }
            if(hold[i]) {
                proposed[i]={{warehouse.robots[i].position,phases[i]}};
                base.reserve(proposed[i]);
            }
        }
        std::array<std::size_t,4> order{0,1,2,3};
        // 시설 퇴장과 작업을 마친 로봇의 충전 복귀를 새 작업 대기열보다 먼저 계획한다.
        std::stable_sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b) {
            return priorityKey(a)<priorityKey(b);
        });
        try {
            for (std::size_t rank=0; rank<order.size(); ++rank) {
                const std::size_t i=order[rank];
                const auto& robot=warehouse.robots[i];
                if(hold[i]) continue;
                if (phases[i] == static_cast<int>(jobs[i].stops.size())) {
                    // 완료 단계가 먼저 기록됐더라도 도크 밖이면 복귀 경로를 계속 만든다.
                    // 상태값만 보고 정지시키면 화면에는 완료로 보이지만 로봇이 현장에 남는다.
                    if(robot.position==robot.home) proposed[i]={{robot.position,phases[i]}};
                    else {
                        Job recovery;
                        recovery.stops.push_back({robot.home,Action::Charge});
                        Grid sensed=warehouse.grid;
                        sensed.queueFlow=true;
                        sensed.walls.insert(person);
                        for(const auto& obstacle:fixed)
                            for(Position cell:obstacle.cells()) sensed.walls.insert(cell);
                        for(int z=0;z<3;++z) for(int queueRank=1;queueRank<=4;++queueRank)
                            sensed.walls.insert(waitingBay(z,queueRank));
                        Reservations local=base;
                        for(std::size_t k=rank+1;k<order.size();++k) {
                            const Position occupied=warehouse.robots[order[k]].position;
                            local.block(occupied,occupied,0);
                        }
                        try {
                            proposed[i]=Planner::find(sensed,robot,recovery,local,{});
                            for(auto& step:proposed[i]) step.phase=phases[i];
                        } catch(const std::runtime_error& error) {
                            waitingReason=error.what(); blockedRoute=true;
                            proposed[i]={{robot.position,phases[i]}};
                        }
                    }
                    base.reserve(proposed[i]);
                    continue;
                }
                Job remaining=jobs[i];
                remaining.stops.erase(remaining.stops.begin(),remaining.stops.begin()+phases[i]);
                const int currentQueue=queuedZone(i);
                bool queueTerminal=false;
                // 현재 단계가 Queue일 때만 자기 대기칸을 예약한다.
                // 미래 작업의 4번 칸을 미리 예약하면 다른 로봇 하나만 제자리에서 멈추게 된다.
                for(std::size_t k=0;k<remaining.stops.size();++k) {
                    if(remaining.stops[k].action==Action::Exit
                       || (remaining.stops[k].action==Action::Drop && facility(remaining.stops[k].position)<0)) {
                        remaining.stops.resize(k+1); break;
                    }
                    if(remaining.stops[k].action!=Action::Queue) continue;
                    if(k>0) {
                        remaining.stops.resize(k);
                        break;
                    }
                    int z=queueZone(remaining.stops[k].position);
                    remaining.stops[k].position=queueTarget(z,i);
                    remaining.stops.resize(1); queueTerminal=true; break;
                }
                // 다음 물건 하역까지를 먼저 계획한다. 출고 후에는 시설 밖까지 포함한다.
                // 긴 예약 전체를 매번 탐색하는 대신 서비스 경계에서 다시 계획한다.
                for(std::size_t k=0;!queueTerminal && k<remaining.stops.size();++k) {
                    if(remaining.stops[k].action!=Action::Drop) continue;
                    std::size_t end=k+1;
                    if(end<remaining.stops.size() && remaining.stops[end].action==Action::Exit
                        && facility(remaining.stops[k].position)>=0) ++end;
                    // 마지막 물건이면 충전/복귀까지 한 번에 계획한다.
                    bool moreWork=false;
                    for(std::size_t j=end;j<remaining.stops.size();++j)
                        if(remaining.stops[j].action==Action::Pick) moreWork=true;
                    if(moreWork) remaining.stops.resize(end);
                    break;
                }
                Grid sensed=warehouse.grid;
                sensed.queueFlow=true;
                sensed.walls.insert(person);
                // 현재 고정 장애물은 사라질 때까지 기다리지 않고 즉시 우회한다.
                for(const auto& obstacle:fixed)
                    for(Position cell:obstacle.cells()) sensed.walls.insert(cell);
                // 대기줄은 전용 차선이다. 일반 이동은 위쪽 통로를 이용한다.
                for(int z=0;z<3;++z) for(int rank=1;rank<=4;++rank) {
                    Position p=waitingBay(z,rank);
                    bool allowed=false;
                    if(currentQueue==z) {
                        Position target=queueTarget(z,i);
                        if(queueRank(z,i)) {
                            const bool alreadyInside=queueZone(robot.position)==z;
                            const int firstX=alreadyInside?robot.position.x:waitingBay(z,4).x;
                            allowed=p.x>=firstX && p.x<=target.x;
                        } else allowed=rank==4;
                    }
                    if(queueTerminal && remaining.stops.back().position==p) allowed=true;
                    if(p==robot.position) allowed=true;
                    if(!allowed) sensed.walls.insert(p);
                }
                // 다른 로봇의 충전 위치는 시간 예약으로만 막는다. 영구 벽이면 뒤 로봇이 출발할 수 없다.
                std::set<Position> homes;
                Reservations local=base;
                for(std::size_t k=rank+1;k<order.size();++k) {
                    const auto p=warehouse.robots[order[k]].position;
                    local.block(p,p,0);
                }
                try {
                    for(const auto& stop:remaining.stops)
                        if(!sensed.walkable(stop.position)) throw std::runtime_error("Service or queue point occupied.");
                    proposed[i]=Planner::find(sensed,robot,remaining,local,homes);
                } catch(const std::runtime_error& error) {
                    waitingReason=error.what(); blockedRoute=true;
                    routeUnavailable[i]=true;
                    proposed[i]={{robot.position,0}};
                    queueTerminal=false;
                }
                for(auto& step:proposed[i]) step.phase+=phases[i];
                if(queueTerminal)
                    for(auto& step:proposed[i]) step.phase=std::min(step.phase,phases[i]+int(remaining.stops.size())-1);
                base.reserve(proposed[i]);
            }
        } catch(const std::runtime_error& error) {
            waitingReason=error.what();
            routeUnavailable.fill(true);
            // 막힌 목표를 매 틱 반복 탐색하지 않는다. 새 환경/입력이 오면 즉시 재시도한다.
            dirty=false; retryAt=ticks+8;
            paths.clear(); waitingForRoute=true; return false;
        }
        paths=std::move(proposed); pathCursors.assign(paths.size(),0); dirty=false; waitingForRoute=blockedRoute;
        if(!blockedRoute) waitingReason.clear();
        ++replans;
        return true;
    }

    // 같은 품목의 미수거 작업끼리 목적지만 교환한다.
    void assignInboundSlot(std::size_t owner) {
        auto& pending=warehouse.pending;
        const auto slotKey=[](const Storage& s) { return std::make_tuple(s.shelf[1],s.shelf[0],s.slot); };
        std::size_t innermost=owner;
        for(std::size_t j=0;j<pending.size();++j)
            if(!picked[j] && pending[j].type==JobType::Inbound && pending[j].sku==pending[owner].sku
                && slotKey(pending[j].storage)<slotKey(pending[innermost].storage)) innermost=j;
        if(innermost==owner) return;
        std::swap(pending[owner].storage,pending[innermost].storage);
        std::swap(pending[owner].dropoff,pending[innermost].dropoff);
        for(auto& route:jobs) for(std::size_t step=0;step<route.stops.size();++step)
            if(route.stops[step].action==Action::Drop
                && (route.owners[step]==owner || route.owners[step]==innermost))
                route.stops[step].position=pending[route.owners[step]].dropoff;
        dirty=true;
    }

    // 불량으로 비운 칸은 아직 보관하지 않은 상품에 재배정한다.
    // 같은 틱의 하차가 모두 끝난 뒤 실행해 이미 보관한 상품은 이동시키지 않는다.
    void reuseRejectedSlots() {
        for(const auto& sku:releasedSkus) {
            std::vector<std::size_t> activeJobs;
            std::vector<Storage> slots;
            const auto key=[](const Storage& s){return std::make_tuple(s.shelf[1],s.shelf[0],s.slot);};
            for(std::size_t j=0;j<warehouse.pending.size();++j) {
                const auto& job=warehouse.pending[j];
                if(job.type!=JobType::Inbound || job.sku!=sku) continue;
                const bool activeJob=jobProgress[j].status!=JobStatus::Completed;
                if(activeJob) activeJobs.push_back(j);
                if(!activeJob && (!jobProgress[j].inspected || jobProgress[j].inspectionPassed)) continue;
                const bool occupied=std::any_of(warehouse.items.begin(),warehouse.items.end(),
                    [&](const auto& entry){return entry.second.storage==job.storage;});
                if(!occupied) slots.push_back(job.storage);
            }
            std::sort(slots.begin(),slots.end(),[&](const Storage& a,const Storage& b){return key(a)<key(b);});
            slots.erase(std::unique(slots.begin(),slots.end()),slots.end());
            std::stable_sort(activeJobs.begin(),activeJobs.end(),[&](std::size_t a,std::size_t b){
                if(picked[a]!=picked[b]) return bool(picked[a]);
                if(picked[a]) return pickupOrder[a]<pickupOrder[b];
                return key(warehouse.pending[a].storage)<key(warehouse.pending[b].storage);
            });
            if(slots.size()<activeJobs.size()) throw std::runtime_error("Inbound slot allocation conflict.");
            for(std::size_t k=0;k<activeJobs.size();++k) {
                auto& job=warehouse.pending[activeJobs[k]];
                if(job.storage==slots[k]) continue;
                job.storage=slots[k]; job.dropoff=accessPoint(job.storage);
                for(auto& route:jobs) for(std::size_t step=0;step<route.stops.size();++step)
                    if(route.owners[step]==activeJobs[k] && route.stops[step].action==Action::Drop)
                        route.stops[step].position=job.dropoff;
                dirty=true;
            }
        }
        releasedSkus.clear();
    }

    void startNextJob(std::size_t robotIndex,int phase) {
        const auto& route=jobs[robotIndex];
        const auto current=route.owners[phase];
        for(std::size_t step=phase+1;step<route.stops.size();++step) {
            const auto next=route.owners[step];
            if(next==current || route.stops[step].action==Action::Charge
                || jobProgress[next].status==JobStatus::Completed) continue;
            started[next]=true; jobProgress[next].status=JobStatus::Running;
            if(jobProgress[next].startTick<0) jobProgress[next].startTick=ticks;
            break;
        }
    }

    // 검수장 Exit 뒤에 같은 로봇의 대체 출고를 삽입한다. 다른 예약의 물품은 제외한다.
    void insertOutboundReplacement(std::size_t robotIndex,std::size_t insertion,const std::string& sku) {
        const auto available=fleetflow::availableItemIds(warehouse.snapshot(),warehouse.pending,sku);
        if(available.empty()) return; // 재고가 없으면 배치 종료 후 자동 입고/보충 출고로 이어진다.
        warehouse.ship(available.front());
        const auto owner=warehouse.pending.size()-1;
        const auto& replacement=warehouse.pending.back();
        started.push_back(false); picked.push_back(false); pickupOrder.push_back(0);
        jobProgress.push_back({}); jobProgress.back().robotId=warehouse.robots[robotIndex].id;
        std::vector<Stop> stops{{replacement.pickup,Action::Pick},{waitingBay(1,4),Action::Queue}};
        for(int t=0;t<5;++t) stops.push_back({warehouse.inspection,Action::Inspect});
        stops.push_back({facilityExit(1),Action::Exit});
        stops.push_back({waitingBay(2,4),Action::Queue});
        stops.push_back({replacement.dropoff,Action::Drop});
        stops.push_back({facilityExit(2),Action::Exit});
        auto& route=jobs[robotIndex];
        route.stops.insert(route.stops.begin()+insertion,stops.begin(),stops.end());
        route.owners.insert(route.owners.begin()+insertion,stops.size(),owner);
        dirty=true;
    }

    // Pick/Drop/Inspect가 실제 완료된 순간에만 재고 및 통계를 변경한다.
    void applyService(std::size_t i, int phase) {
        auto& route=jobs[i];
        const std::size_t owner=route.owners[phase];
        const auto& job=warehouse.pending[owner];
        auto& robot=warehouse.robots[i];
        switch(route.stops[phase].action) {
        case Action::Exit:
            for(int z=0;z<3;++z) if(facilityOwners[z]==int(i)) facilityOwners[z]=-1;
            dirty=true;
            break;
        case Action::Pick:
            if(job.type==JobType::Inbound) assignInboundSlot(owner);
            picked[owner]=true;
            pickupOrder[owner]=++pickupSerial;
            robot.carrying=job.itemId;
            if(job.type==JobType::Outbound) warehouse.items.erase(job.itemId);
            break;
        case Action::Drop:
            if(job.type==JobType::Inbound)
                warehouse.items.emplace(job.itemId,Item{job.itemId,job.storage,job.sku});
            else ++warehouse.completedShipments;
            robot.carrying.reset(); ++completed;
            jobProgress[owner].status=JobStatus::Completed;
            jobProgress[owner].completionTick=ticks;
            startNextJob(i,phase);
            break;
        case Action::Inspect:
            if(phase+1==static_cast<int>(route.stops.size()) || route.stops[phase+1].action!=Action::Inspect) {
                ++warehouse.completedInspections;
                jobProgress[owner].inspected=true;
                jobProgress[owner].inspectionPassed=!inspectionFails(random);
                if(!jobProgress[owner].inspectionPassed) {
                    // 불통과 물품은 즉시 폐기하고 목적지 반입·출고 단계를 건너뛴다.
                    rejected.push_back({job.itemId,job.sku,job.type});
                    if(job.type==JobType::Inbound) releasedSkus.insert(job.sku);
                    robot.carrying.reset(); ++completed;
                    jobProgress[owner].status=JobStatus::Completed;
                    jobProgress[owner].completionTick=ticks;
                    // 검수 시설의 출구는 반드시 통과하고, 그 뒤 같은 작업의 목적지 단계만 제거한다.
                    std::size_t eraseBegin=std::min<std::size_t>(phase+2,route.stops.size());
                    std::size_t eraseEnd=eraseBegin;
                    while(eraseEnd<route.stops.size() && route.owners[eraseEnd]==owner
                        && route.stops[eraseEnd].action!=Action::Charge) ++eraseEnd;
                    route.stops.erase(route.stops.begin()+eraseBegin,route.stops.begin()+eraseEnd);
                    route.owners.erase(route.owners.begin()+eraseBegin,route.owners.begin()+eraseEnd);
                    if(job.type==JobType::Outbound) {
                        const std::string sku=job.sku.empty()?job.itemId:job.sku;
                        insertOutboundReplacement(i,eraseBegin,sku);
                    }
                    startNextJob(i,phase);
                    dirty=true;
                }
            }
            break;
        default: break; // Queue/Charge는 단계 진행만 필요하다.
        }
    }
public:
    std::vector<FixedObstacle> fixed;
    std::vector<RejectedItem> rejected;
    Position person{20,20}, moving{1,5};
    int ticks=0, replans=0;
    bool waitingForRoute=false;
    std::string waitingReason;
    explicit LiveSimulation(Warehouse& state, unsigned seed=std::random_device{}())
        : warehouse(state),random(seed) {}
    bool running() const { return active; }
    int cooldownTicks() const { return cooldown; }
    std::string trafficState() const {
        std::ostringstream out;
        for(std::size_t i=0;i<warehouse.robots.size();++i)
            out<<" R"<<i+1<<warehouse.robots[i].position<<" phase="<<phases[i]<<"/"<<jobs[i].stops.size();
        for(int z=0;z<3;++z) { out<<" Q"<<z<<" owner="<<facilityOwners[z]<<":"; for(auto i:facilityQueues[z]) out<<i+1<<","; }
        return out.str()+" "+waitingReason;
    }

    // UI/테스트는 공통 입력 함수를 사용한다. 벽·시설·로봇·장애물 칸에는 들어가지 못한다.
    bool movePerson(Position delta) {
        if(distance({0,0},delta)!=1) return false;
        Position next{person.x+delta.x,person.y+delta.y};
        if(!warehouse.grid.walkable(next) || next.y>22 || robotAt(next) || fixedAt(next) || forkliftContains(moving,next))
            return false;
        person=next; dirty=true; return true;
    }

    // 작업을 네 로봇에 순환 배정하고 서비스 목록을 만든다. 아직 재고는 바뀌지 않는다.
    void begin() {
        if(active || warehouse.pending.empty()) return;
        jobs.clear(); jobs.resize(4);
        phases.assign(4,0); started.assign(warehouse.pending.size(),false);
        picked.assign(warehouse.pending.size(),false);
        pickupOrder.assign(warehouse.pending.size(),0); pickupSerial=0; releasedSkus.clear();
        jobProgress.assign(warehouse.pending.size(),{});
        for(std::size_t j=0;j<jobProgress.size();++j) jobProgress[j].robotId=int(j%4)+1;
        completed=0; paths.clear(); pathCursors.clear(); dirty=true; active=true;
        robotBlocks.fill(""); routeUnavailable.fill(false); movedThisTick.fill(false);
        for(auto& q:facilityQueues) q.clear();
        facilityOwners.fill(-1);
        for(std::size_t i=0;i<4;++i) {
            auto append=[&](Position p,Action action,std::size_t owner) {
                jobs[i].stops.push_back({p,action}); jobs[i].owners.push_back(owner);
            };
            if(i>=warehouse.pending.size()) continue;
            started[i]=true;
            jobProgress[i].status=JobStatus::Running; jobProgress[i].startTick=ticks;
            for(std::size_t task=i;task<warehouse.pending.size();task+=4) {
                const auto& job=warehouse.pending[task];
                if(job.type==JobType::Inbound) append(waitingBay(0,4),Action::Queue,task);
                append(job.pickup,Action::Pick,task);
                if(job.type==JobType::Inbound) append(facilityExit(0),Action::Exit,task);
                append(waitingBay(1,4),Action::Queue,task);
                for(int t=0;t<5;++t) append(warehouse.inspection,Action::Inspect,task);
                append(facilityExit(1),Action::Exit,task);
                if(job.type==JobType::Outbound) append(waitingBay(2,4),Action::Queue,task);
                append(job.dropoff,Action::Drop,task);
                if(job.type==JobType::Outbound) append(facilityExit(2),Action::Exit,task);
            }
            for(int t=0;t<3;++t) append(warehouse.robots[i].home,Action::Charge,jobs[i].owners.back());
        }
        // 첫 작업도 실제 대기열 꼬리까지의 이동거리 순으로 4→3→2→1 자리를 배정한다.
        for(int zone=0;zone<3;++zone) {
            std::vector<std::size_t> candidates;
            for(std::size_t i=0;i<warehouse.robots.size();++i)
                if(!jobs[i].stops.empty() && jobs[i].stops.front().action==Action::Queue
                    && queueZone(jobs[i].stops.front().position)==zone) candidates.push_back(i);
            std::stable_sort(candidates.begin(),candidates.end(),[&](std::size_t a,std::size_t b) {
                return routeDistance(warehouse.robots[a].position,waitingBay(zone,4))
                    < routeDistance(warehouse.robots[b].position,waitingBay(zone,4));
            });
            facilityQueues[zone]=std::move(candidates);
        }
    }

    // UI 표시용 스냅샷: 실행 도중에도 실제 재고와 완료/대기 건수를 그대로 보여 준다.
    Warehouse::Frame snapshot() const {
        auto frame=warehouse.snapshot();
        frame.totalJobs=started.size(); frame.completedJobs=completed;
        frame.jobProgress=jobProgress;
        if(active) for(std::size_t i=0;i<started.size();++i)
            if(!started[i]) frame.waitingIndices.push_back(i);
        frame.waitingJobs=frame.waitingIndices.size();
        return frame;
    }

    std::vector<RobotActivity> robotActivities() const {
        std::vector<RobotActivity> result(warehouse.robots.size());
        const std::array<std::string,3> zones{"입고","검수","출고"};
        for(std::size_t i=0;i<result.size();++i) {
            const auto& robot=warehouse.robots[i];
            if(!active || i>=jobs.size() || phases[i]>=int(jobs[i].stops.size())) continue;
            const auto& stop=jobs[i].stops[phases[i]];
            const int z=queuedZone(i);
            std::string destination;
            if(z>=0) destination=zones[z]+" 대기열 · "+std::to_string(queueRank(z,i))+"번째";
            else if(stop.action==Action::Charge) destination="충전 도크로 복귀";
            else destination="목적지 ("+std::to_string(stop.position.x)+", "+std::to_string(stop.position.y)+")";
            if(!robotBlocks[i].empty()) {
                result[i]={robotBlocks[i],destination,true}; continue;
            }
            if(robot.position==stop.position) {
                if(stop.action==Action::Inspect) { result[i]={"검수 중","상품 품질 확인",false}; continue; }
                if(stop.action==Action::Charge) { result[i]={"충전 중","도크 복귀 완료",false}; continue; }
                if(stop.action==Action::Pick) { result[i]={"상품 상차 중",destination,false}; continue; }
                if(stop.action==Action::Drop) { result[i]={"상품 하차 중",destination,false}; continue; }
            }
            if(z>=0 && !movedThisTick[i] && (robot.position==queueTarget(z,i)
                || (paths.size()>i && paths[i].size()==1 && !routeUnavailable[i]))) {
                result[i]={zones[z]+" 순번 대기",destination,true}; continue;
            }
            if(routeUnavailable[i]) {
                result[i]={"경로 확보 대기","이동 가능한 경로 재확인",true}; continue;
            }
            if(!movedThisTick[i] && paths.size()>i && pathCursors.size()>i && !paths[i].empty()) {
                const auto cursor=std::min(pathCursors[i],paths[i].size()-1);
                const auto& next=paths[i][std::min(cursor+1,paths[i].size()-1)];
                if(next.position==robot.position && next.phase==phases[i]) {
                    result[i]={"통로 순서 대기","충돌 방지 경로에 따라 대기",true}; continue;
                }
            }
            std::string label=robot.carrying?"상품 운반 중":"상품 수거 이동";
            if(z>=0) label=zones[z]+" 대기열 이동";
            else if(stop.action==Action::Inspect) label="검수장 이동";
            else if(stop.action==Action::Exit) label="시설 퇴장 중";
            else if(stop.action==Action::Charge) label="도크 복귀 중";
            result[i]={label,destination,false};
        }
        return result;
    }

    // 화면에는 현재 로봇 위치부터 남은 경로만 복사한다. 재탐색 중에는 직전 경로를 유지한다.
    std::vector<std::vector<Position>> remainingPaths() const {
        std::vector<std::vector<Position>> result(warehouse.robots.size());
        if(!active || paths.size()!=warehouse.robots.size() || pathCursors.size()!=paths.size()) return result;
        for(std::size_t i=0;i<paths.size();++i) {
            auto& route=result[i];
            route.push_back(warehouse.robots[i].position);
            if(paths[i].empty()) continue;
            const std::size_t cursor=std::min(pathCursors[i],paths[i].size()-1);
            for(std::size_t step=cursor+1;step<paths[i].size();++step)
                if(route.back()!=paths[i][step].position) route.push_back(paths[i][step].position);
        }
        return result;
    }

    // 원자적 한 틱: 환경 갱신 → 재계획 → 다음 이동 안전검사 → 이동/서비스 적용.
    void tick() {
        robotBlocks.fill(""); movedThisTick.fill(false);
        ++ticks; updateFixed();
        if(active) updateQueues();
        if(active && (dirty || (paths.empty() && ticks>=retryAt))) plan();
        int nextClock=nextPatrolClock(patrolClock,0);
        Position nextMoving=patrolAt(nextClock);
        if(active && !paths.empty()) {
            std::vector<Step> next(paths.size());
            std::vector<bool> canMove(paths.size(), true);
            for(std::size_t i=0;i<paths.size();++i) {
                if(paths[i].empty()) { canMove[i]=false; continue; }
                const auto cursor=std::min(pathCursors[i],paths[i].size()-1);
                next[i]=paths[i][std::min(cursor+1,paths[i].size()-1)];
                Position p=next[i].position;
                if(p==person) robotBlocks[i]="작업자 통과 대기";
                else if(fixedAt(p)) robotBlocks[i]="고정 장애물 대기";
                else if(forkliftContains(moving,p) || forkliftContains(nextMoving,p)) robotBlocks[i]="지게차 통과 대기";
                if(!robotBlocks[i].empty()) canMove[i]=false;
            }

            // 같은 칸을 원하면 시설 사용자와 대기열 선두가 먼저 이동한다.
            // 로봇 번호순으로 판정하면 뒤 로봇이 입구를 선점해 FIFO 대기열이 교착된다.
            std::vector<std::size_t> movementOrder(paths.size());
            std::iota(movementOrder.begin(),movementOrder.end(),0);
            std::stable_sort(movementOrder.begin(),movementOrder.end(),[&](std::size_t a,std::size_t b) {
                return priorityKey(a)<priorityKey(b);
            });
            for(std::size_t rank=0;rank<movementOrder.size();++rank) {
                const std::size_t i=movementOrder[rank];
                if(!canMove[i]) continue;
                const Position p=next[i].position;
                for(std::size_t earlier=0;earlier<rank;++earlier) {
                    const std::size_t j=movementOrder[earlier];
                    if(!canMove[j]) continue;
                    if(p==next[j].position
                        || (p==warehouse.robots[j].position && next[j].position==warehouse.robots[i].position)) {
                        canMove[i]=false;
                        robotBlocks[i]="R"+std::to_string(warehouse.robots[j].id)+" 통과 대기";
                        break;
                    }
                }
            }
            // 앞 로봇이 막히면 그 칸으로 들어오려던 뒤 로봇도 막는다.
            // 반대로 앞 로봇이 떠나는 경우에는 여러 로봇이 한 틱에 한 칸씩 함께 전진할 수 있다.
            bool changed=true;
            while(changed) {
                changed=false;
                for(std::size_t i=0;i<paths.size();++i) if(canMove[i])
                    for(std::size_t j=0;j<paths.size();++j) if(i!=j
                        && next[i].position==warehouse.robots[j].position
                        && (!canMove[j] || next[j].position==warehouse.robots[j].position)) {
                        canMove[i]=false; robotBlocks[i]="R"+std::to_string(warehouse.robots[j].id)+" 통과 대기";
                        changed=true; break;
                    }
            }
            bool anyBlocked=false;
            for(std::size_t i=0;i<paths.size();++i) {
                if(!canMove[i]) { anyBlocked=true; continue; }
                movedThisTick[i]=warehouse.robots[i].position!=next[i].position;
                warehouse.robots[i].position=next[i].position;
                if(next[i].phase>phases[i]) applyService(i,phases[i]);
                phases[i]=next[i].phase;
                if(pathCursors[i]+1<paths[i].size()) ++pathCursors[i];
                if(pathCursors[i]+1>=paths[i].size() && phases[i]<int(jobs[i].stops.size())) dirty=true;
            }
            reuseRejectedSlots();
            waitingForRoute=anyBlocked;
            if(anyBlocked) dirty=true;
            bool done=true;
            for(std::size_t i=0;i<paths.size();++i)
                if(phases[i]!=int(jobs[i].stops.size())
                    || warehouse.robots[i].position!=warehouse.robots[i].home) done=false;
            if(done) { active=false; warehouse.pending.clear(); paths.clear(); pathCursors.clear(); }
        }
        // 경로가 없거나 로봇이 대기해도 지게차의 네 칸이 로봇을 덮치지 않는다.
        bool forkliftBlocked=false;
        for(Position cell:forkliftCells(nextMoving)) forkliftBlocked|=robotAt(cell);
        if(forkliftBlocked) { dirty=true; }
        else { patrolClock=nextClock; moving=nextMoving; }
    }
};
