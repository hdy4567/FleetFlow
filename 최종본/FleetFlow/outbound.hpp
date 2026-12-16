#pragma once
#include "engine.hpp"

namespace fleetflow {

inline std::vector<std::string> availableItemIds(const Warehouse::Frame& frame,
    const std::vector<Job>& jobs,const std::string& sku) {
    std::set<std::string> reserved;
    for(const auto& job:jobs) reserved.insert(job.itemId);
    std::vector<std::string> result;
    for(const auto& entry:frame.items) {
        const std::string& itemSku=entry.second.sku.empty()?entry.second.id:entry.second.sku;
        if(itemSku==sku && !reserved.count(entry.first)) result.push_back(entry.first);
    }
    // 물품 ID의 문자 순서와 무관하게 위쪽 라인, 선반, 칸 순으로 선택한다.
    std::sort(result.begin(),result.end(),[&](const std::string& a,const std::string& b) {
        const auto& left=frame.items.at(a).storage;
        const auto& right=frame.items.at(b).storage;
        return std::make_tuple(left.shelf[1],left.shelf[0],left.slot,a)
             < std::make_tuple(right.shelf[1],right.shelf[0],right.slot,b);
    });
    return result;
}

inline std::size_t availableQuantity(const Warehouse::Frame& frame,
    const std::vector<Job>& jobs,const std::string& sku) {
    return availableItemIds(frame,jobs,sku).size();
}

struct OutboundRequest {
    std::size_t id=0;
    std::string sku;
    int quantity=0;
    std::vector<std::string> itemIds;
};

// 현재 재고의 SKU를 직접 사용해 수량 출고를 예약한다. 이미 예약된 물품은 제외한다.
class OutboundManager {
    std::size_t nextRequestId=1;
    std::vector<std::string> availableItems(const Warehouse& warehouse,const std::string& sku) const {
        return availableItemIds(warehouse.snapshot(),warehouse.queue(),sku);
    }
public:
    std::size_t availableQuantity(const Warehouse& warehouse,const std::string& sku) const {
        return availableItems(warehouse,sku).size();
    }
    OutboundRequest createRequest(Warehouse& warehouse,const std::string& sku,int quantity) {
        if(sku.empty() || quantity<=0) throw std::runtime_error("Invalid outbound request.");
        auto selected=availableItems(warehouse,sku);
        if(static_cast<std::size_t>(quantity)>selected.size())
            throw std::runtime_error("Insufficient unreserved inventory.");
        selected.resize(static_cast<std::size_t>(quantity));
        Warehouse candidate=warehouse;
        for(const auto& itemId:selected) candidate.ship(itemId);
        warehouse=std::move(candidate);
        return {nextRequestId++,sku,quantity,std::move(selected)};
    }
};

// 최초 요청 수량에서 실제 출고 성공 수량만 차감한다. 예약·불량은 완료로 세지 않는다.
class OutboundReplacement {
    std::map<std::string,int> needed;
    std::set<std::size_t> counted;
public:
    void begin(const std::vector<Job>& jobs) {
        needed.clear(); counted.clear();
        for(const auto& job:jobs) if(job.type==JobType::Outbound)
            ++needed[job.sku.empty()?job.itemId:job.sku];
    }
    void collect(const std::vector<Job>& jobs,const std::vector<JobProgress>& progress) {
        if(jobs.size()!=progress.size()) throw std::runtime_error("Outbound completion size mismatch.");
        for(std::size_t i=0;i<jobs.size();++i)
            if(jobs[i].type==JobType::Outbound && progress[i].status==JobStatus::Completed
                && progress[i].inspected && progress[i].inspectionPassed && counted.insert(jobs[i].jobId).second) {
                auto& quantity=needed[jobs[i].sku.empty()?jobs[i].itemId:jobs[i].sku];
                quantity=std::max(0,quantity-1);
            }
    }
    int remaining() const {
        int count=0; for(const auto& entry:needed) count+=entry.second; return count;
    }
    int reserveAvailable(Warehouse& warehouse,OutboundManager& manager) {
        int count=0;
        for(auto& entry:needed) {
            const int reserved=int(std::count_if(warehouse.queue().begin(),warehouse.queue().end(),[&](const Job& job){
                return job.type==JobType::Outbound && (job.sku.empty()?job.itemId:job.sku)==entry.first;
            }));
            const int quantity=std::min(std::max(0,entry.second-reserved),int(manager.availableQuantity(warehouse,entry.first)));
            if(!quantity) continue;
            manager.createRequest(warehouse,entry.first,quantity);
            count+=quantity;
        }
        return count;
    }
};

// 예약된 물품이 아직 선반에 있을 때만 강조한다. 로봇이 수거하면 즉시 사라진다.
inline std::vector<Storage> outboundLocations(const std::vector<Job>& jobs,const Warehouse::Frame& frame) {
    std::vector<Storage> result;
    for(const auto& job:jobs) {
        const auto item=frame.items.find(job.itemId);
        if(job.type==JobType::Outbound && item!=frame.items.end()
            && item->second.storage==job.storage) result.push_back(job.storage);
    }
    return result;
}

inline void outboundSelfTest() {
    {
        Warehouse w;
        w.initializeInventory({{"SPARE",{"A1",1},"TEMP-1"},{"OTHER",{"B1",1},"TEMP-2"}});
        OutboundManager manager; OutboundReplacement replacement;
        Job failed{JobType::Outbound,"BAD",{},{},{"A1",2},{},{},"TEMP-1"};
        Job inbound=failed; inbound.type=JobType::Inbound;
        JobProgress rejected; rejected.status=JobStatus::Completed; rejected.inspected=true; rejected.inspectionPassed=false;
        JobProgress passed=rejected; passed.inspectionPassed=true;
        replacement.begin({failed,failed,failed});
        replacement.collect({failed,failed,inbound,failed},{rejected,rejected,rejected,passed});
        require(replacement.remaining()==2,"replacement must count outbound failures only");
        require(replacement.reserveAvailable(w,manager)==1 && replacement.remaining()==2,
            "replacement must retain shortage and reserve available SKU only");
        require(replacement.reserveAvailable(w,manager)==0 && w.queue().size()==1,"duplicate replacement reservation");
        const auto firstJobs=w.queue(); w.run(false);
        replacement.collect(firstJobs,{passed});
        replacement.collect(firstJobs,{passed});
        require(replacement.remaining()==1,"successful shipment was counted more than once");
        w.receive("NEW",{"A1",1},"TEMP-1"); w.run(false);
        require(replacement.reserveAvailable(w,manager)==1 && replacement.remaining()==1,"replacement did not resume after restock");
        replacement.collect({failed},{rejected});
        require(replacement.remaining()==1,"replacement rejection was not retried");
        replacement.collect(w.queue(),{passed});
        require(replacement.remaining()==0,"replacement success did not complete request");
    }
    {
        Warehouse ordered;
        ordered.initializeInventory({
            {"INITIAL_1",{"A1",1},"TEMP-1"},
            {"INITIAL_2",{"A1",2},"TEMP-1"},
            {"INITIAL_10",{"A2",5},"TEMP-1"},
            {"BOX_1",{"A1",3},"TEMP-1"},
            {"INITIAL_12",{"A3",2},"TEMP-1"},
            {"OTHER",{"B1",1},"TEMP-2"}
        });
        OutboundManager manager;
        const auto first=manager.createRequest(ordered,"TEMP-1",2);
        require(first.itemIds==std::vector<std::string>{"INITIAL_1","INITIAL_2"},
            "outbound selection followed ID instead of storage order");
        const auto next=manager.createRequest(ordered,"TEMP-1",3);
        require(next.itemIds==std::vector<std::string>{"BOX_1","INITIAL_10","INITIAL_12"},
            "outbound failed to skip reserved slots or preserve line order");
        require(manager.availableQuantity(ordered,"TEMP-2")==1,"outbound selected another SKU");
    }
    Warehouse warehouse;
    warehouse.receiveBatch({
        {"P1_1",{"A1",1},"TEMP-1"},{"P1_2",{"A1",2},"TEMP-1"},
        {"P1_3",{"A1",3},"TEMP-1"},{"P1_4",{"A1",4},"TEMP-1"},
        {"P1_5",{"A1",5},"TEMP-1"},{"P2_1",{"B1",1},"TEMP-2"}
    });
    warehouse.run(false);
    OutboundManager outbound;
    require(outbound.availableQuantity(warehouse,"TEMP-1")==5,"SKU outbound available quantity");
    const auto request=outbound.createRequest(warehouse,"TEMP-1",4);
    require(request.itemIds.size()==4 && warehouse.queue().size()==4,"SKU quantity outbound reservation");
    require(outbound.availableQuantity(warehouse,"TEMP-1")==1,"reserved outbound inventory was selectable");
    require(outboundLocations(warehouse.queue(),warehouse.snapshot()).size()==4,"outbound target locations");
    expectError([&]{ outbound.createRequest(warehouse,"TEMP-1",2); });
    warehouse.run(false);
    require(outbound.availableQuantity(warehouse,"TEMP-1")==1 && warehouse.shipments()==4,
        "SKU quantity outbound completion");
}

} // namespace fleetflow
