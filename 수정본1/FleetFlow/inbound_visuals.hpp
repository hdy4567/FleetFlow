#pragma once
#include "engine.hpp"
#include <SFML/Graphics.hpp>

struct ProductVisual {
    std::string sku, name;
    sf::Color color;
};

inline const std::array<ProductVisual,5>& inboundProducts() {
    static const std::array<ProductVisual,5> products{{
        {"TEMP-1","품목 1",sf::Color(239,113,92)},
        {"TEMP-2","품목 2",sf::Color(241,178,72)},
        {"TEMP-3","품목 3",sf::Color(80,166,217)},
        {"TEMP-4","품목 4",sf::Color(102,190,139)},
        {"TEMP-5","품목 5",sf::Color(163,116,219)}
    }};
    return products;
}

inline const ProductVisual& productForSku(const std::string& sku) {
    for(const auto& product:inboundProducts()) if(product.sku==sku) return product;
    static const ProductVisual unknown{"","기타",sf::Color(148,163,184)};
    return unknown;
}

struct InboundTruckState {
    int startTick=0;
    std::size_t cargoCount=0;
    mutable int departureTick=-1;
};

inline float inboundTruckX(int ticks,const InboundTruckState& state) {
    if(state.departureTick>=0)
        return 242.f+12.f*float(std::max(0,ticks-state.departureTick));
    const float progress=std::min(1.f,std::max(0.f,float(ticks-state.startTick)/12.f));
    return 35.f+(242.f-35.f)*progress;
}

inline bool inboundCargoUnloaded(const Warehouse::Frame& frame,const std::vector<Job>& jobs,std::size_t index) {
    const auto& job=jobs[index];
    // 검수 불통과로 폐기된 상품도 이미 하역을 마쳤다. 화면에서 트럭에 다시 싣지 않는다.
    if(index<frame.jobProgress.size()) {
        const auto& progress=frame.jobProgress[index];
        if(progress.inspected || progress.status==JobStatus::Completed) return true;
    }
    if(frame.items.count(job.itemId)!=0) return true;
    for(const auto& robot:frame.robots)
        if(robot.carrying && *robot.carrying==job.itemId) return true;
    return false;
}

inline std::size_t inboundCargoRemaining(const Warehouse::Frame& frame,const std::vector<Job>& jobs) {
    std::size_t remaining=0;
    for(std::size_t i=0;i<jobs.size();++i)
        if(jobs[i].type==JobType::Inbound && !inboundCargoUnloaded(frame,jobs,i)) ++remaining;
    return remaining;
}

template<class RectFn,class LabelFn,class CircleFn>
inline void drawInboundTruck(const Warehouse::Frame& frame,const std::vector<Job>& jobs,
    int ticks,const InboundTruckState& state,bool running,
    RectFn&& rect,LabelFn&& label,CircleFn&& circle) {
    (void)running;
    // 창고 지도에서는 트럭 유무와 관계없이 입고 차량용 도로를 항상 표시한다.
    rect(21,704,876,32,sf::Color(50,62,73));
    for(float x=32;x<880;x+=48) rect(x,719,25,2,sf::Color(202,214,220));
    if(state.cargoCount==0) return;
    const std::size_t remaining=inboundCargoRemaining(frame,jobs);
    if(remaining==0 && state.departureTick<0) state.departureTick=ticks;
    const float truckX=inboundTruckX(ticks,state);
    if(truckX>917.f) return;
    rect(truckX,700,57,24,sf::Color(44,116,205));
    rect(truckX+57,707,24,17,sf::Color(235,151,54));
    rect(truckX+62,710,12,7,sf::Color(203,231,247));
    std::size_t shown=0;
    for(std::size_t i=0;i<jobs.size() && shown<12;++i) {
        const auto& job=jobs[i];
        if(job.type==JobType::Inbound && !inboundCargoUnloaded(frame,jobs,i)) {
            rect(truckX+5+float((shown%6)*8),703+float((shown/6)*8),7,7,productForSku(job.sku).color);
            ++shown;
        }
    }
    circle(truckX+14,725,5,sf::Color(22,30,38));
    circle(truckX+64,725,5,sf::Color(22,30,38));
    label(truckX,680,remaining?"입고 트럭 · 하역 대기 "+std::to_string(remaining)+"개":"입고 트럭 · 출발 중",12,sf::Color(93,174,239));
}

inline void inboundVisualSelfTest() {
    InboundTruckState truck{10,5,-1};
    require(inboundTruckX(10,truck)==35.f,"inbound truck arrival start");
    require(inboundTruckX(22,truck)==242.f,"inbound truck arrival end");
    truck.departureTick=30;
    require(inboundTruckX(31,truck)>242.f,"empty inbound truck did not depart");
    require(inboundTruckX(115,truck)>917.f,"empty inbound truck did not leave the screen");
    Warehouse warehouse;
    warehouse.receive("REJECTED",{"A1",1});
    warehouse.receive("WAITING",{"A1",2});
    const auto jobs=warehouse.queue();
    auto frame=warehouse.snapshot();
    frame.jobProgress.resize(jobs.size());
    frame.jobProgress[0].inspected=true;
    frame.jobProgress[0].inspectionPassed=false;
    frame.jobProgress[0].status=JobStatus::Completed;
    require(inboundCargoRemaining(frame,jobs)==1,"rejected inbound cargo reappeared in truck count");
    int cargoBoxes=0;
    InboundTruckState rejectedTruck{0,2,-1};
    auto draw=[&](int tick) {
        cargoBoxes=0;
        drawInboundTruck(frame,jobs,tick,rejectedTruck,true,
            [&](float,float,float w,float h,sf::Color){ if(w==7 && h==7) ++cargoBoxes; },
            [](float,float,const std::string&,unsigned,sf::Color){},
            [](float,float,float,sf::Color){});
    };
    draw(20);
    require(cargoBoxes==1 && rejectedTruck.departureTick<0,"truck drew discarded cargo or left before unloading");
    frame.jobProgress[1]=frame.jobProgress[0];
    draw(30);
    require(cargoBoxes==0 && rejectedTruck.departureTick==30,"all-rejected cargo prevented truck departure");
    draw(90);
    require(cargoBoxes==0 && inboundTruckX(90,rejectedTruck)>917.f,"discarded cargo returned after truck departure");
}
