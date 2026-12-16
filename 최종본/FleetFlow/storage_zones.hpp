#pragma once
#include "engine.hpp"

inline char productZone(const std::string& sku) {
    if(sku.size()==6 && sku.substr(0,5)=="TEMP-" && sku[5]>='1' && sku[5]<='5')
        return char('A'+sku[5]-'1');
    return 0;
}
inline std::vector<Storage> freeProductSlots(const Warehouse& warehouse,const std::string& sku) {
    std::vector<Storage> slots;
    const auto state=warehouse.snapshot(); const char zone=productZone(sku);
    for(char row='1';row<='4';++row) for(char col='A';col<='E';++col) {
        if(zone && col!=zone) continue;
        for(int slot=1;slot<=5;++slot) {
            Storage location{std::string{col,row},slot};
            bool occupied=std::any_of(state.items.begin(),state.items.end(),
                [&](const auto& item){return item.second.storage==location;});
            bool reserved=std::any_of(warehouse.queue().begin(),warehouse.queue().end(),
                [&](const Job& job){return job.type==JobType::Inbound && job.storage==location;});
            if(!occupied && !reserved) slots.push_back(location);
        }
    }
    return slots;
}
inline void reserveZonedInbound(Warehouse& warehouse,const std::string& sku,int count,int& serial) {
    const auto slots=freeProductSlots(warehouse,sku);
    if(count<=0 || slots.size()<static_cast<std::size_t>(count))
        throw std::runtime_error("Product zone has insufficient free slots.");
    std::vector<InboundRequest> requests;
    for(int i=0;i<count;++i) requests.push_back({"BOX_"+std::to_string(serial+i),slots[i],sku});
    warehouse.receiveBatch(requests); serial+=count;
}
inline void initializeZonedStock(Warehouse& warehouse) {
    std::vector<InboundRequest> stock;
    // 첫 두 줄은 가득 채우고 세 번째 줄은 선반마다 2개, 네 번째 줄은 비운다.
    for(int product=0;product<5;++product) for(int row=1;row<=3;++row) for(int slot=1;slot<=(row<3?5:2);++slot)
        stock.push_back({"INITIAL_"+std::to_string(stock.size()+1),
            {std::string{char('A'+product),char('0'+row)},slot},"TEMP-"+std::to_string(product+1)});
    warehouse.initializeInventory(stock);
}
