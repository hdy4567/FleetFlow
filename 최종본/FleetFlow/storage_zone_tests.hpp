#pragma once
#include "storage_zones.hpp"
#include "replenishment.hpp"
inline void storageZoneSelfTest() {
    Warehouse w; initializeZonedStock(w);
    require(w.count()==60 && w.queue().empty() && w.inspections()==0 && w.shipments()==0,"initial inventory generated work or wrong stock");
    for(const auto& entry:w.snapshot().items)
        require(entry.second.storage.shelf[0]==productZone(entry.second.sku),"initial stock outside SKU zone");
    for(int i=0;i<5;++i) require(stockOfSku(w,"TEMP-"+std::to_string(i+1))==12,"initial SKU count");
    std::array<int,4> rows{};
    for(const auto& entry:w.snapshot().items) ++rows.at(entry.second.storage.shelf[1]-'1');
    require(rows==std::array<int,4>{25,25,10,0},"initial stock must fill first two rows, partially fill third and leave fourth empty");
    expectError([&]{initializeZonedStock(w);}); require(w.count()==60,"initialization reset existing stock");
    int serial=1;
    reserveZonedInbound(w,"TEMP-2",8,serial);
    require(w.queue().size()==8 && freeProductSlots(w,"TEMP-2").empty(),"zone capacity/reservation accounting");
    for(const auto& job:w.queue()) require(job.storage.shelf[0]=='B',"manual inbound outside assigned zone");
    expectError([&]{reserveZonedInbound(w,"TEMP-2",1,serial);});
    require(w.queue().size()==8 && serial==9,"full zone caused partial reservation");
    w.clear();
    int shipped=0;
    for(const auto& entry:w.snapshot().items) if(entry.second.sku=="TEMP-1" && shipped++<10) w.ship(entry.first);
    const auto added=replenishLowStock(w,{{"TEMP-1",3,8}});
    require(added.size()==6 && projectedStockOfSku(w,"TEMP-1")==8,"3-to-8 restock rule");
    for(const auto& request:added) require(request.storage.shelf[0]=='A',"restock outside assigned zone");
    require(replenishLowStock(w,{{"TEMP-1",3,8}}).empty(),"duplicated automatic inbound");
}
