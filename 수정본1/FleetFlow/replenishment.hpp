#pragma once
#include "engine.hpp"

// 출고 담당 모듈이 Warehouse에 출고 작업을 등록한 뒤 호출하는 자동보충 연결부.
// 현재 재고 - 예약 출고 + 예약 입고를 계산하고, 부족분을 빈 렉에 입고 예약한다.
struct RestockRule {
    std::string sku;
    std::size_t reorderPoint = 1;
    std::size_t targetStock = 4;
};

inline std::size_t stockOfSku(const Warehouse& warehouse, const std::string& sku) {
    const auto frame = warehouse.snapshot();
    return static_cast<std::size_t>(std::count_if(frame.items.begin(), frame.items.end(),
        [&](const auto& entry) {
            const std::string& itemSku = entry.second.sku.empty() ? entry.second.id : entry.second.sku;
            return itemSku == sku;
        }));
}

inline int projectedStockOfSku(const Warehouse& warehouse, const std::string& sku) {
    int projected = static_cast<int>(stockOfSku(warehouse, sku));
    for (const auto& job : warehouse.queue()) {
        const std::string& jobSku = job.sku.empty() ? job.itemId : job.sku;
        if (jobSku == sku) projected += job.type == JobType::Inbound ? 1 : -1;
    }
    return std::max(0, projected);
}

inline std::vector<InboundRequest> replenishLowStock(
    Warehouse& warehouse, const std::vector<RestockRule>& rules) {
    Warehouse candidate = warehouse;
    std::vector<InboundRequest> created;
    std::set<std::string> configuredSkus;
    for (const auto& rule : rules) {
        if (rule.sku.empty() || rule.targetStock <= rule.reorderPoint)
            throw std::runtime_error("Restock rule requires SKU and target stock above reorder point.");
        if (!configuredSkus.insert(rule.sku).second)
            throw std::runtime_error("Duplicate restock rule for SKU.");
        int projected = projectedStockOfSku(candidate, rule.sku);
        if (projected > static_cast<int>(rule.reorderPoint)) continue;
        int needed = static_cast<int>(rule.targetStock) - projected;
        for (int unit = 0; unit < needed; ++unit) {
            std::optional<Storage> empty;
            const auto state = candidate.snapshot();
            for (char row = '1'; row <= '4' && !empty; ++row)
                for (char col = 'A'; col <= 'E' && !empty; ++col)
                    for (int slot = 1; slot <= 5 && !empty; ++slot) {
                        Storage location{std::string{col, row}, slot};
                        bool occupied = std::any_of(state.items.begin(), state.items.end(),
                            [&](const auto& entry) { return entry.second.storage == location; });
                        bool requested = std::any_of(candidate.queue().begin(), candidate.queue().end(),
                            [&](const Job& job) {
                                return job.type == JobType::Inbound && job.storage == location;
                            });
                        if (!occupied && !requested) empty = location;
                    }
            if (!empty) throw std::runtime_error("No empty storage location for replenishment.");
            int serial = 1;
            std::string itemId;
            bool duplicate = false;
            do {
                itemId = "RESTOCK_" + std::to_string(serial++);
                duplicate = candidate.contains(itemId)
                    || std::any_of(candidate.queue().begin(), candidate.queue().end(),
                        [&](const Job& job) { return job.itemId == itemId; });
            } while (duplicate);
            InboundRequest request{itemId, *empty, rule.sku};
            candidate.receive(request.itemId, request.storage, request.sku);
            created.push_back(request);
        }
    }
    warehouse = std::move(candidate);
    return created;
}

inline void replenishmentSelfTest() {
    Warehouse demandDriven;
    demandDriven.receiveBatch({
        {"FAST_1", {"A1", 1}, "FAST"}, {"FAST_2", {"A2", 1}, "FAST"},
        {"SLOW_1", {"B1", 1}, "SLOW"}
    });
    demandDriven.run(false);
    demandDriven.ship("FAST_1");
    demandDriven.ship("FAST_2");
    auto replenished = replenishLowStock(demandDriven, {
        {"FAST", 1, 4}, {"SLOW", 0, 2}
    });
    require(replenished.size()==4, "outbound demand did not trigger replenishment");
    require(projectedStockOfSku(demandDriven, "FAST")==4,
            "projected stock ignored outbound or inbound jobs");
    demandDriven.run(false);
    require(stockOfSku(demandDriven, "FAST")==4 && stockOfSku(demandDriven, "SLOW")==1,
            "demand-driven replenishment produced wrong SKU stock");
    require(demandDriven.shipments()==2, "demand-driven outbound was not completed");
}
