#pragma once
#include "inbound_visuals.hpp"

// 완료한 출고 화물은 다음 배치의 재고/진행 정보와 분리해 차량에 보존한다.
struct OutboundTruckState {
    std::size_t orderId=0;
    int startTick=0, departureTick=-1;
    std::map<std::string,int> requested;
    std::map<std::size_t,std::string> expected;
    std::set<std::size_t> resolved;
    std::vector<std::string> cargo;
};

inline int outboundTruckRemaining(const OutboundTruckState& truck) {
    int remaining=0;
    for(const auto& entry:truck.requested)
        remaining+=std::max(0,entry.second-int(std::count(truck.cargo.begin(),truck.cargo.end(),entry.first)));
    return remaining;
}

inline float outboundTruckX(int ticks,const OutboundTruckState& truck) {
    if(truck.departureTick>=0 && ticks>=truck.startTick+24)
        return 748.f+12.f*float(std::max(0,ticks-truck.departureTick));
    const float progress=std::clamp(float(ticks-truck.startTick)/24.f,0.f,1.f);
    return 35.f+(748.f-35.f)*progress;
}

class OutboundTruckFleet {
    std::size_t nextOrderId=1, activeOrderId=0;
public:
    std::vector<OutboundTruckState> trucks;
    void begin(const std::vector<Job>& jobs,int ticks,bool continuation=false) {
        if(std::none_of(jobs.begin(),jobs.end(),[](const Job& job){return job.type==JobType::Outbound;})) return;
        if(continuation) {
            auto found=std::find_if(trucks.begin(),trucks.end(),[&](const OutboundTruckState& truck){return truck.orderId==activeOrderId;});
            if(found==trucks.end() || found->departureTick>=0)
                throw std::runtime_error("Original outbound truck is unavailable for replacement cargo.");
            for(const auto& job:jobs) if(job.type==JobType::Outbound) found->expected.emplace(job.jobId,job.sku);
            return;
        }
        OutboundTruckState truck;
        truck.orderId=activeOrderId=nextOrderId++;
        truck.startTick=ticks;
        for(const auto& job:jobs) if(job.type==JobType::Outbound) {
            truck.expected.emplace(job.jobId,job.sku); ++truck.requested[job.sku];
        }
        if(!truck.expected.empty()) trucks.push_back(std::move(truck));
    }
    // UI 탭과 무관하게 새 스냅샷이 발표될 때만 갱신한다. draw는 상태를 바꾸지 않는다.
    void update(const Warehouse::Frame& frame,const std::vector<Job>& jobs,int ticks) {
        for(auto& truck:trucks) {
            if(truck.departureTick>=0) continue;
            if(frame.jobProgress.size()==jobs.size()) for(std::size_t i=0;i<jobs.size();++i) {
                const auto& job=jobs[i]; const auto& progress=frame.jobProgress[i];
                if(job.type!=JobType::Outbound || !truck.expected.count(job.jobId)
                    || progress.status!=JobStatus::Completed || !truck.resolved.insert(job.jobId).second) continue;
                if(progress.inspected && progress.inspectionPassed) truck.cargo.push_back(truck.expected.at(job.jobId));
            }
            if(outboundTruckRemaining(truck)==0)
                truck.departureTick=std::max(ticks,truck.startTick+24)+6;
        }
        trucks.erase(std::remove_if(trucks.begin(),trucks.end(),[&](const OutboundTruckState& truck) {
            return outboundTruckX(ticks,truck)>897.f;
        }),trucks.end());
    }
};

template<class RectFn,class LabelFn,class CircleFn>
inline void drawOutboundTrucks(const OutboundTruckFleet& fleet,int ticks,
    RectFn&& rect,LabelFn&& label,CircleFn&& circle) {
    for(const auto& truck:fleet.trucks) {
        const float x=outboundTruckX(ticks,truck);
        if(x>897.f) continue;
        // 기존 트럭과 같은 크기의 청록색 출고 차량. 상품 색상은 적재 후에도 보존한다.
        rect(x,700,57,24,sf::Color(24,141,119));
        rect(x+3,703,51,18,sf::Color(27,91,84));
        rect(x+57,707,24,17,sf::Color(67,170,146));
        rect(x+62,710,12,7,sf::Color(205,235,236));
        rect(x+79,718,3,4,sf::Color(255,231,168));
        for(std::size_t i=0;i<truck.cargo.size() && i<12;++i)
            rect(x+5+float(i%6)*8,703+float(i/6)*8,7,7,productForSku(truck.cargo[i]).color);
        circle(x+14,725,5,sf::Color(22,30,38)); circle(x+64,725,5,sf::Color(22,30,38));
        circle(x+14,725,2,sf::Color(154,177,182)); circle(x+64,725,2,sf::Color(154,177,182));
        std::string message="출고 트럭 · 적재 "+std::to_string(truck.cargo.size())+"개";
        if(truck.departureTick>=0) message+=ticks>=truck.departureTick?" · 출발 중":" · 적재 완료";
        else message+=" / 대기 "+std::to_string(outboundTruckRemaining(truck))+"개";
        label(std::min(x,657.f),680,message,11,sf::Color(94,215,175));
    }
}
