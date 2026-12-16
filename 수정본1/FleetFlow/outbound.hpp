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
