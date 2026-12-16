#pragma once
#include "live.hpp"
#include "inbound_visuals.hpp"
#include "outbound_visuals.hpp"
#include "outbound.hpp"
#include "job_history.hpp"
#include "route_overlay.hpp"
#include <SFML/Graphics.hpp>

// UI는 작업 스레드의 창고를 읽지 않고, 완료 시 전달받은 이 복사본만 그린다.
struct Scene {
    Warehouse::Frame frame;
    std::vector<FixedObstacle> fixed;
    std::vector<Job> queue;
    Position moving{1,5}, person{20,20};
    std::vector<RobotActivity> activities;
    int ticks=0, cooldown=35;
    bool waiting=false;
    int selectedRobot=0;
    std::vector<std::vector<Position>> routes;
    bool quantityEditing=false;
    std::string quantityDraft;
    InboundTruckState truck;
    OutboundTruckFleet outboundTrucks;
};

// 외부 이미지 없이 도형으로 그리는 관제 화면. 정적 바닥/선반은 한 번만 렌더링한다.
class WarehouseView {
    sf::Font font;
    sf::RenderTexture background;
    sf::RenderTarget* target=nullptr;
    const sf::Color ink{31,48,61}, muted{114,131,141}, teal{0,137,124};
    const std::array<sf::Color,4> colors{{{57,166,255},{255,157,72},{179,137,255},{54,210,178}}};
    std::array<sf::Vector2f,4> robotPixels{};
    sf::Vector2f moverPixel{}, personPixel{};
    float forkliftAngle=0.f;
    bool initialized=false;
    // 공통 도형/문자 도우미. 렌더링은 UI 스레드에서만 실행한다.
    void box(float x,float y,float w,float h,sf::Color fill) {
        sf::RectangleShape s({w,h}); s.setPosition(x,y); s.setFillColor(fill); target->draw(s);
    }
    void circle(float x,float y,float radius,sf::Color fill) {
        sf::CircleShape s(radius,20); s.setOrigin(radius,radius); s.setPosition(x,y); s.setFillColor(fill); target->draw(s);
    }
    void round(float x,float y,float w,float h,float r,sf::Color fill) {
        box(x+r,y,w-2*r,h,fill); box(x,y+r,w,h-2*r,fill);
        for(float cx:{x+r,x+w-r}) for(float cy:{y+r,y+h-r}) circle(cx,cy,r,fill);
    }
    void text(float x,float y,const std::string& value,unsigned size,sf::Color color) {
        sf::Text s(sf::String::fromUtf8(value.begin(),value.end()),font,size);
        s.setPosition(x,y); s.setFillColor(color); target->draw(s);
    }
    // 위에서 본 차체 전체를 함께 회전해 포크가 진행 방향을 향하도록 한다.
    void drawForklift(sf::Vector2f position) {
        sf::RenderStates states;
        states.transform.translate(position).rotate(forkliftAngle);
        auto rect=[&](float x,float y,float w,float h,sf::Color color) {
            sf::RectangleShape shape({w,h}); shape.setPosition(x,y); shape.setFillColor(color);
            target->draw(shape,states);
        };
        auto disc=[&](float x,float y,float r,sf::Color color) {
            sf::CircleShape shape(r,16); shape.setOrigin(r,r); shape.setPosition(x,y); shape.setFillColor(color);
            target->draw(shape,states);
        };
        auto rounded=[&](float x,float y,float w,float h,float r,sf::Color color) {
            rect(x+r,y,w-2*r,h,color); rect(x,y+r,w,h-2*r,color);
            for(float cx:{x+r,x+w-r}) for(float cy:{y+r,y+h-r}) disc(cx,cy,r,color);
        };
        // 네 개의 타이어, 둥근 후방 무게추, 열린 운전석과 전방 마스트/포크.
        rounded(-18,-15,36,32,5,{12,23,28,110});
        for(float x:{-13.f,3.f}) for(float y:{-16.f,10.f}) {
            rounded(x,y,9,6,2,{17,24,29});
            rect(x+1,y+2,7,2,{61,72,77});
        }
        rounded(-17,-12,29,24,5,{172,113,29});
        rounded(-17,-12,27,22,5,{237,180,52});
        rounded(-16,-10,9,18,3,{250,198,72});
        rect(-14,-5,4,1,{181,130,38}); rect(-14,-2,4,1,{181,130,38});
        rect(-14,1,4,1,{181,130,38});
        rounded(-7,-9,14,18,2,{50,67,72});
        rounded(-5,-4,6,8,2,{24,35,42});
        rounded(-6,-5,3,10,1,{91,108,112});
        disc(4,0,3,{19,31,38}); disc(4,0,1.5f,{107,133,136});
        rect(3,-.6f,3,1.2f,{165,183,180});
        // 운전석 보호 프레임과 가로 보강대.
        rect(-8,-10,17,2,{243,206,108}); rect(-8,8,17,2,{243,206,108});
        rect(-8,-10,2,20,{245,197,72}); rect(7,-10,2,20,{255,219,125});
        rect(-1,-9,1.5f,18,{148,171,167,150});
        // 전방 리프트 프레임과 서로 떨어진 두 갈래 포크.
        rect(10,-12,3,24,{42,54,61}); rect(11,-10,1,20,{132,152,160});
        for(float y:{-8.f,5.f}) {
            rect(12,y,7,3,{156,174,181}); rect(12,y,7,1,{223,232,230});
        }
        rect(7,-12,3,2,{255,246,190}); rect(7,10,3,2,{255,246,190});
        rect(-17,-8,2,3,{210,82,51}); rect(-17,5,2,3,{210,82,51});
        disc(-7,-10,2,{113,78,25}); disc(-7,-10,1.3f,{255,220,115});
    }
    // 실제 이동 방향으로만 픽셀을 보간한다. 각 축을 따로 이동시켜 모서리를 가로지르지 않는다.
    static void advance(sf::Vector2f& from,sf::Vector2f to,float amount) {
        float dx=to.x-from.x,dy=to.y-from.y;
        float step=std::min(std::abs(dx),amount);
        from.x+=(dx<0?-step:step); amount-=step;
        step=std::min(std::abs(dy),amount); from.y+=(dy<0?-step:step);
    }
    // 정적 지도: 콘크리트 외곽, 어두운 도로, 차선과 선반 프레임을 캐시한다.
    void makeBackground() {
        if(!background.create(1280,860)) throw std::runtime_error("Cannot create map texture");
        target=&background; background.clear(sf::Color::Transparent);
        round(20,112,878,625,14,{24,39,50});
        box(ox+cell,oy+cell,39*cell,25*cell,{34,50,61});
        Grid grid;
        // 바닥 타일은 낮은 대비로 표시해 실제 이동 통로를 읽기 쉽게 한다.
        for(int y=1;y<26;++y) for(int x=1;x<40;++x)
            if(grid.walkable({x,y})) box(ox+x*cell,oy+y*cell,cell-1,cell-1,{37,54,65});
        for(int y:{5,10,15}) for(int x=2;x<39;x+=2)
            box(ox+x*cell,oy+(y+1)*cell-1,8,2,{78,96,105});
        for(int x:{8,15,22,29}) for(int y=2;y<20;y+=2)
            box(ox+(x+1)*cell-1,oy+y*cell,2,7,{78,96,105});
        // 시설 바닥은 서로 다른 색과 번호로 구별한다.
        const std::array<int,4> left{1,11,21,32}, width{9,9,10,8};
        const std::array<sf::Color,4> tones{{{51,48,81},{32,70,87},{28,75,68},{84,66,41}}};
        for(int i=0;i<4;++i) box(ox+left[i]*cell,oy+24*cell,width[i]*cell,2*cell,tones[i]);
        for(Position p:grid.walls) {
            bool shelf=p.y>=2 && p.y<=19 && (p.y-2)%5<3 && p.x>=3 && p.x<=35 && (p.x-3)%7<5;
            if(!shelf) { box(ox+p.x*cell,oy+p.y*cell,cell,cell,{24,39,50}); }
        }
        for(int r=0;r<4;++r) for(int c=0;c<5;++c) {
            float x=ox+(3+c*7)*cell,y=oy+(2+r*5)*cell;
            round(x+2,y+4,5*cell,3*cell,5,{20,32,42});
            round(x,y,5*cell,3*cell-1,5,{83,103,115});
            box(x+4,y+5,5*cell-8,3*cell-10,{55,75,88});
            box(x+4,y+27,5*cell-8,3,{124,145,153});
            text(x+9,y+5,std::string{char('A'+c),char('1'+r)},14,{228,238,239});
            text(x+65,y+7,"P"+std::to_string(c+1),9,productForSku("TEMP-"+std::to_string(c+1)).color);
            for(float bx:{x+2,x+5*cell-4}) for(float by:{y+5,y+3*cell-8}) box(bx,by,2,3,{177,192,197});
        }
        const std::array<std::string,4> names{"01  충전 도크","02  입고 구역","03  검수 구역","04  출고 구역"};
        for(int i=0;i<4;++i) text(ox+left[i]*cell+5,646,names[i],13,{190,211,218});
        background.display();
    }
public:
    static constexpr float cell=21,ox=28,oy=125;
    static sf::Vector2f center(Position p) { return {ox+(p.x+.5f)*cell,oy+(p.y+.5f)*cell}; }
    WarehouseView() {
        if(!font.loadFromFile("C:/Windows/Fonts/malgun.ttf")) throw std::runtime_error("Cannot load font");
        makeBackground();
    }
    // 지도·차량·장애물·제어판을 공통 색상/간격으로 그린다. UI 입력 좌표는 기존과 같다.
    void draw(sf::RenderTarget& canvas,const Scene& scene,const Storage& selected,int selectedProduct,int outboundQuantity,
              const std::vector<Job>& scheduled,bool running,bool paused,
              float speed,const std::string& speedLabel,const std::string& message,float dt,
              int viewMode,std::size_t page,const JobHistory& history,bool snap=false) {
        target=&canvas; canvas.clear({232,238,238});
        round(20,16,48,48,13,teal);
        for(int i=0;i<3;++i) box(32.f+i*9,29,5,23.f-i*5,{211,246,229});
        text(82,15,"FLEET / 물류 관제",27,ink);
        text(84,54,"WAREHOUSE OPERATIONS     /     창고 A동",12,muted);
        for(int tab=0;tab<3;++tab) {
            const float x=356.f+tab*122.f;
            round(x,26,114,34,9,viewMode==tab?teal:sf::Color(226,235,230));
            text(x+18,34,std::array<std::string,3>{"창고 지도","작업 현황","완료 이력"}[tab],13,
                viewMode==tab?sf::Color::White:ink);
        }
        round(723,26,175,34,17,{215,229,226});
        circle(740,43,4,paused?sf::Color(190,137,56):teal);
        text(752,32,paused?"시뮬레이션 정지":(running?"물류 운반 중":"작업 준비 완료"),13,ink);
        text(28,88,"LIVE FLOOR",12,muted);
        text(686,88,"20 RACKS  /  4 ROBOTS",11,muted);
        const auto& frame=scene.frame;
        const auto& displayedJobs=running?scheduled:scene.queue;
        const auto targetLocations=fleetflow::outboundLocations(displayedJobs,frame);
        const sf::Color targetColor(231,77,138);
        if(viewMode==0) {
        canvas.draw(sf::Sprite(background.getTexture()));
        // 선반의 물건 점유는 먼저 100칸 배열로 만들어 반복 재고 검색을 없앤다.
        std::string stock[4][5][5];
        for(const auto& entry:frame.items) {
            const auto& item=entry.second; const auto& s=item.storage;
            stock[s.shelf[1]-'1'][s.shelf[0]-'A'][s.slot-1]=item.sku;
        }
        for(int r=0;r<4;++r) for(int c=0;c<5;++c) {
            float x=ox+(3+c*7)*cell,y=oy+(2+r*5)*cell;
            const std::string name{char('A'+c),char('1'+r)};
            if(name==selected.shelf) {
                box(x,y,5*cell,3,{69,227,191}); box(x,y,3,3*cell,{69,227,191});
                box(x+5*cell-3,y,3,3*cell,{69,227,191}); box(x,y+3*cell-3,5*cell,3,{69,227,191});
            }
            for(int s=0;s<5;++s) {
                float sx=x+s*cell+4;
                const bool occupied=!stock[r][c][s].empty();
                const sf::Color itemColor=occupied?productForSku(stock[r][c][s]).color:sf::Color(43,61,73);
                round(sx,y+34,14,20,2,itemColor);
                if(occupied) box(sx+6,y+34,2,7,{247,232,204});
                if(std::find(targetLocations.begin(),targetLocations.end(),Storage{name,s+1})!=targetLocations.end()) {
                    box(sx-2,y+32,18,2,targetColor); box(sx-2,y+54,18,2,targetColor);
                    box(sx-2,y+32,2,24,targetColor); box(sx+14,y+32,2,24,targetColor);
                }
                text(sx+4,y+41,std::to_string(s+1),9,occupied?sf::Color(55,55,55):sf::Color(133,155,167));
            }
        }
        for(int zone=0;zone<3;++zone) {
            bool busy=false; for(const auto& r:frame.robots) if(facility(r.position)==zone) busy=true;
            box(ox+facilityGateLeft(zone)*cell,oy+23*cell+8,cell,5,busy?sf::Color(242,173,67):sf::Color(60,188,154));
            box(ox+facilityExitX(zone)*cell,oy+23*cell+8,cell,5,{93,174,239});
            text(ox+facilityGateLeft(zone)*cell+4,oy+22*cell,"v",13,{60,220,154});
            text(ox+facilityExitX(zone)*cell+4,oy+22*cell,"^",13,{93,174,239});
            for(int id=1;id<=4;++id) {
                Position p=waitingBay(zone,id);
                box(ox+p.x*cell+2,oy+p.y*cell+16,17,2,{172,147,80});
                text(ox+p.x*cell+7,oy+p.y*cell+1,std::to_string(id),10,{203,190,139});
            }
        }
        // 계산된 남은 A* 경로를 로봇 색으로 표시한다. 선택한 로봇은 선명하고 나머지는 흐리다.
        RouteOverlay::draw(canvas,scene.routes,scene.selectedRobot,ox,oy,cell,colors);
        // 고정 장애물은 실제 2×2 영역에 안전 줄무늬 프레임과 남은 시간을 표시한다.
        for(const auto& o:scene.fixed) {
            float x=ox+o.position.x*cell,y=oy+o.position.y*cell;
            round(x+1,y+1,40,40,4,{228,174,68});
            for(int i=0;i<5;++i) {
                box(x+3+i*8,y+2,4,5,{60,49,35}); box(x+3+i*8,y+35,4,5,{60,49,35});
            }
            round(x+4,y+8,34,26,3,{114,62,49});
            text(x+8,y+8,"STOP",9,{255,223,185});
            text(x+13,y+19,std::to_string(o.remaining),10,{255,242,221});
        }
        // 이동 애니메이션은 실제 격자 판정과 분리한다. 일시정지 시 픽셀도 고정한다.
        float amount=paused?0:cell*dt*speed/.12f;
        for(std::size_t i=0;i<frame.robots.size();++i) {
            auto to=center(frame.robots[i].position);
            if(!initialized || snap) robotPixels[i]=to; else advance(robotPixels[i],to,amount);
            auto p=robotPixels[i]; const auto& r=frame.robots[i];
            circle(p.x,p.y+3,11,{20,32,41});
            box(p.x-11,p.y-6,4,13,{11,21,29}); box(p.x+7,p.y-6,4,13,{11,21,29});
            round(p.x-8,p.y-9,16,18,4,colors[i]);
            round(p.x-6,p.y-6,12,11,3,{225,239,241});
            text(p.x-3,p.y-7,std::to_string(r.id),10,{40,59,70});
            box(p.x-5,p.y+6,10,2,{31,75,87}); circle(p.x+5,p.y-7,1,{244,255,215});
            if(r.carrying) {
                round(p.x+4,p.y-14,10,9,2,{219,168,99}); box(p.x+8,p.y-14,2,5,{249,211,150});
            }
        }
        const auto forkliftCenter=[&](Position p){ return sf::Vector2f(ox+(p.x+1.f)*cell,oy+(p.y+1.f)*cell); };
        if(!initialized || snap) { moverPixel=forkliftCenter(scene.moving); personPixel=center(scene.person); forkliftAngle=0.f; }
        else {
            const auto before=moverPixel;
            advance(moverPixel,forkliftCenter(scene.moving),amount);
            const auto delta=moverPixel-before;
            if(std::abs(delta.x)>.001f) forkliftAngle=delta.x>0?0.f:180.f;
            else if(std::abs(delta.y)>.001f) forkliftAngle=delta.y>0?90.f:270.f;
            advance(personPixel,center(scene.person),paused?0:cell*dt/0.07f);
        }
        drawForklift(moverPixel);
        auto h=personPixel;
        circle(h.x,h.y+4,8,{22,37,46});
        box(h.x-4,h.y+4,3,6,{172,203,222}); box(h.x+1,h.y+4,3,6,{172,203,222});
        round(h.x-6,h.y-3,12,10,3,{38,197,181}); box(h.x-1,h.y-2,2,8,{222,249,216});
        circle(h.x,h.y-7,5,{238,185,96}); box(h.x-6,h.y-7,12,2,{255,220,122});
        // 도로 밖으로 나가는 차량과 라벨은 창고 패널 경계에서 잘라낸다.
        const auto previousView=target->getView();
        sf::View roadView(sf::FloatRect(21,674,876,63));
        roadView.setViewport(sf::FloatRect(21.f/1280.f,674.f/860.f,876.f/1280.f,63.f/860.f));
        target->setView(roadView);
        drawInboundTruck(frame,scheduled,scene.ticks,scene.truck,running,
            [&](float x,float y,float w,float height,sf::Color color){ box(x,y,w,height,color); },
            [&](float x,float y,const std::string& value,unsigned size,sf::Color color){ text(x,y,value,size,color); },
            [&](float x,float y,float radius,sf::Color color){ circle(x,y,radius,color); });
        drawOutboundTrucks(scene.outboundTrucks,scene.ticks,
            [&](float x,float y,float w,float height,sf::Color color){ box(x,y,w,height,color); },
            [&](float x,float y,const std::string& value,unsigned size,sf::Color color){ text(x,y,value,size,color); },
            [&](float x,float y,float radius,sf::Color color){ circle(x,y,radius,color); });
        target->setView(previousView);
        } else {
            round(20,112,878,626,14,{249,251,249});
            text(42,128,viewMode==1?"입출고 작업 현황":"완료 이력 · 이번 실행 실적",23,ink);
            const auto current=currentJobs(frame,scene.queue,scheduled,running);
            const auto performance=history.performance();
            if(viewMode==1) {
                const auto waiting=std::count_if(current.begin(),current.end(),[](const CurrentJob& job){
                    return job.progress.status==JobStatus::Waiting;
                });
                text(42,166,"대기 "+std::to_string(waiting)+"   진행 "+std::to_string(current.size()-waiting)
                    +"   전체 "+std::to_string(current.size()),16,teal);
                text(42,192,"완료된 작업은 완료 이력으로 이동합니다.",13,muted);
            } else {
                text(42,166,"입고 "+std::to_string(performance.inbound)+"건   출고 "+std::to_string(performance.outbound)
                    +"건   검수 "+std::to_string(performance.inspected)+"건   불통과 "+std::to_string(performance.failed)+"건",16,teal);
                text(42,192,"R1 "+std::to_string(performance.robots[0])+" / R2 "+std::to_string(performance.robots[1])
                    +" / R3 "+std::to_string(performance.robots[2])+" / R4 "+std::to_string(performance.robots[3])+"건 완료",13,muted);
            }
            round(40,224,836,35,6,{226,235,230});
            text(50,232,"작업 번호",12,ink); text(137,232,"상태",12,ink); text(190,232,"구분",12,ink);
            text(240,232,"품목 / 물품",12,ink); text(385,232,"로봇",12,ink); text(440,232,"위치",12,ink);
            text(500,232,"검수",12,ink); if(viewMode==2) text(610,232,"완료 시각",12,ink);
            const std::size_t count=viewMode==1?current.size():history.records.size();
            constexpr std::size_t perPage=9;
            const std::size_t pages=std::max<std::size_t>(1,(count+perPage-1)/perPage);
            const std::size_t shownPage=std::min(page,pages-1);
            for(std::size_t row=0;row<perPage && shownPage*perPage+row<count;++row) {
                const float y=270.f+row*42.f;
                if(row%2) round(40,y-4,836,36,4,{243,247,244});
                const std::size_t index=shownPage*perPage+row;
                JobStatus status=JobStatus::Completed; JobType type=JobType::Inbound;
                std::string item,sku,location,completedAt; int robot=0; bool inspected=false,inspectionPassed=true; std::size_t jobId=0;
                if(viewMode==1) {
                    const auto& entry=current[index]; status=entry.progress.status; type=entry.job.type;
                    item=entry.job.itemId; sku=entry.job.sku; robot=entry.progress.robotId; inspected=entry.progress.inspected;
                    inspectionPassed=entry.progress.inspectionPassed;
                    location=entry.job.storage.shelf+"-"+std::to_string(entry.job.storage.slot); jobId=entry.job.jobId;
                } else {
                    const auto& entry=history.records[count-1-index]; type=entry.type; item=entry.itemName; sku=entry.sku;
                    robot=entry.robotId; inspected=entry.inspected; inspectionPassed=entry.inspectionPassed; location=entry.location;
                    completedAt=entry.completedAt; jobId=entry.jobId;
                }
                const auto stateColor=status==JobStatus::Waiting?muted:status==JobStatus::Running?sf::Color(52,133,214):teal;
                const std::string shortItem=item.size()>12?item.substr(0,10)+"..":item;
                const std::string product=sku.empty()?shortItem:productForSku(sku).name+" "+shortItem;
                text(50,y,jobNumber(jobId),12,ink);
                text(137,y,status==JobStatus::Waiting?"대기":status==JobStatus::Running?"진행":"완료",13,stateColor);
                text(190,y,type==JobType::Inbound?"입고":"출고",13,ink);
                text(240,y,product,11,ink);
                text(385,y,robot?"R"+std::to_string(robot):"미배정",12,ink); text(440,y,location,12,ink);
                const auto inspectionColor=!inspected?muted:(inspectionPassed?teal:sf::Color(205,76,76));
                text(500,y,inspectionText(type,inspected,inspectionPassed),12,inspectionColor);
                if(viewMode==2) text(610,y,completedAt,11,ink);
            }
            if(!count) text(50,282,viewMode==1?"현재 대기·진행 작업이 없습니다.":"완료된 작업이 없습니다.",15,muted);
            round(45,690,95,34,8,{226,235,230}); text(72,697,"이전",13,ink);
            round(150,690,95,34,8,{226,235,230}); text(177,697,"다음",13,ink);
            text(270,697,std::to_string(shownPage+1)+" / "+std::to_string(pages)+" 페이지 · 전체 "+std::to_string(count)+"건",13,muted);
        }
        initialized=true;
        // 오른쪽: 선택 → 실행 → 통계 → 로봇 카드 순서로 배치한다.
        round(917,16,347,722,14,{249,251,249});
        text(934,30,"CONTROL CENTER",12,teal);
        // 비동기 틱의 실행 여부는 매 프레임 바뀌므로 제목은 업무 상태만 표시한다.
        text(934,56,paused?"일시정지":(running?"운반 진행 중":"새 작업 준비"),23,ink);
        text(934,93,"선택 품목의 지정 구역으로 입고합니다",13,muted);
        const auto& products=inboundProducts();
        for(int i=0;i<int(products.size());++i) {
            const float x=934.f+i*63.f;
            round(x,120,57,28,7,i==selectedProduct?products[i].color:sf::Color(232,239,236));
            circle(x+12,134,5,products[i].color);
            text(x+21,124,"P"+std::to_string(i+1),12,i==selectedProduct?sf::Color::White:ink);
        }
        const auto available=fleetflow::availableQuantity(frame,displayedJobs,products[selectedProduct].sku);
        text(934,154,std::string(1,char('A'+selectedProduct))+"구역 입고  ·  출고 가능 "+std::to_string(available)+"개",13,ink);
        auto control=[&](float x,float y,float w,const std::string& value,bool primary,bool disabled) {
            round(x,y,w,40,8,disabled?sf::Color(237,240,237):(primary?teal:sf::Color(226,235,230)));
            text(x+(value.size()<3?w/2-4:14),y+10,value,14,disabled?muted:(primary?sf::Color::White:ink));
        };
        control(934,178,55,"-",false,running);
        if(scene.quantityEditing && !running) {
            round(995,178,194,40,8,teal); round(997,180,190,36,7,{244,249,246});
            const std::string typed=scene.quantityDraft.empty()?"숫자 입력 후 Enter":scene.quantityDraft+"개  |";
            text(scene.quantityDraft.empty()?1022.f:1060.f,188,typed,14,ink);
        } else {
            round(995,178,194,40,8,running?sf::Color(237,240,237):sf::Color(232,240,235));
            text(1054,188,std::to_string(outboundQuantity)+"개 품목 예약",14,running?muted:ink);
        }
        control(1195,178,55,"+",false,running);
        control(934,229,146,"선택 품목 입고",false,running); control(1090,229,160,"선택 품목 출고",false,running);
        control(934,280,146,"작업 실행",true,running); control(1090,280,160,"예약 취소",false,running);
        control(934,331,146,"입고 예제",false,running); control(1090,331,160,"전체 출고 예제",false,running);
        control(934,382,146,paused?"재개":"일시정지",false,false); control(1090,382,160,"속도  "+speedLabel+"×",false,false);
        text(934,432,"경로 표시",12,muted);
        for(int choice=0;choice<=4;++choice) {
            const float x=1002.f+choice*49.f;
            const bool active=scene.selectedRobot==choice;
            round(x,426,44,28,7,active?teal:sf::Color(226,235,230));
            text(x+(choice?12:8),432,choice?"R"+std::to_string(choice):"전체",11,active?sf::Color::White:ink);
        }
        const std::array<std::string,3> values{std::to_string(frame.items.size()),std::to_string(frame.inspected),std::to_string(frame.shipped)};
        for(int i=0;i<3;++i) {
            float x=934.f+i*108;
            round(x,464,99,50,8,{232,240,235});
            text(x+12,469,std::array<std::string,3>{"재고","검수 처리","출고 완료"}[i],11,muted);
            text(x+12,483,values[i],19,ink);
        }
        std::size_t waiting=running?frame.waitingJobs:scene.queue.size();
        text(934,524,"대기 "+std::to_string(waiting)+"건",14,ink);
        text(1020,525,"불통과 "+std::to_string(history.performance().failed)+"건",12,{205,76,76});
        text(1118,525,running?"완료 "+std::to_string(frame.completedJobs)+" / "+std::to_string(frame.totalJobs):"예약 가능",12,muted);
        if(running && frame.totalJobs) {
            round(934,546,316,4,2,{222,231,224});
            float filled=316.f*float(frame.completedJobs)/float(frame.totalJobs);
            if(filled>4) round(934,546,filled,4,2,teal);
        }
        if(waiting) {
            std::size_t index=running?frame.waitingIndices.front():0;
            const auto& job=displayedJobs[index];
            const std::string itemName=job.sku.empty()?job.itemId:productForSku(job.sku).name;
            text(934,555,"다음  "+itemName+"  ·  "+job.storage.shelf+"-"+std::to_string(job.storage.slot),12,muted);
        } else text(934,555,running?"현재 배정된 작업을 처리하고 있습니다":"품목별 지정 구역에 입고합니다",12,muted);
        for(std::size_t i=0;i<frame.robots.size();++i) {
            float y=583.f+float(i)*40; const auto& r=frame.robots[i];
            const auto activity=i<scene.activities.size()?scene.activities[i]:RobotActivity{};
            if(scene.selectedRobot==r.id) round(934,y-3,316,38,6,{222,238,232});
            circle(946,y+9,6,colors[i]); text(961,y,"R0"+std::to_string(r.id),13,ink);
            text(1005,y,paused?"일시정지":activity.label,12,
                paused?muted:(activity.waiting?sf::Color(169,111,39):teal));
            text(1005,y+17,paused?"재개 시 · "+activity.label:activity.detail,10,muted);
        }
        round(20,750,1244,90,12,{249,251,249});
        text(36,756,message,14,ink);
        std::string targets="출고 대상: ";
        if(targetLocations.empty()) targets+="없음";
        for(std::size_t i=0;i<targetLocations.size() && i<8;++i) {
            if(i) targets+=", ";
            targets+=targetLocations[i].shelf+"-"+std::to_string(targetLocations[i].slot);
        }
        if(targetLocations.size()>8) targets+=" 외 "+std::to_string(targetLocations.size()-8)+"곳";
        text(36,779,targets,12,targetColor);
        text(36,803,"방향키 / WASD  사람 이동     SPACE  일시정지",11,muted);
        text(36,822,"황색 줄무늬  통로 차단    황색 지게차  2×2 자유 순환    청록색 조끼  사람",10,muted);
        text(815,803,"차단 구역  "+std::to_string(scene.fixed.size())+"곳",11,ink);
        text(815,822,scene.fixed.empty()?"다음 생성  "+std::to_string(scene.cooldown)+"틱":"사거리 · 모서리 2×2 차단",10,muted);
        text(1090,803,"TIME  "+std::to_string(scene.ticks),11,ink);
    }
};
