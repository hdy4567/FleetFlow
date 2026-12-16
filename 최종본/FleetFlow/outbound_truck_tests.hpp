#pragma once
#include "outbound_visuals.hpp"

inline void outboundTruckSelfTest() {
    const auto job=[](std::size_t id,JobType type,const std::string& sku) {
        Job result{};
        result.type=type; result.itemId="TRUCK_"+std::to_string(id);
        result.jobId=id; result.sku=sku;
        return result;
    };
    const auto completed=[](bool passed) {
        JobProgress result;
        result.status=JobStatus::Completed;
        result.inspected=true; result.inspectionPassed=passed;
        return result;
    };

    OutboundTruckState motion;
    motion.startTick=10;
    require(outboundTruckX(10,motion)==35.f,"outbound truck arrival start");
    require(outboundTruckX(22,motion)>35.f && outboundTruckX(22,motion)<748.f,
        "outbound truck arrival interpolation");
    require(outboundTruckX(34,motion)==748.f,"outbound truck docking position");
    motion.departureTick=40;
    require(outboundTruckX(22,motion)<748.f,"scheduled departure skipped outbound truck arrival");
    require(outboundTruckX(39,motion)==748.f && outboundTruckX(40,motion)==748.f,
        "outbound truck departed before dwell finished");
    require(outboundTruckX(41,motion)==760.f,"outbound truck departure speed");

    // Reservations without outbound work do not create a truck.
    OutboundTruckFleet fleet;
    const std::vector<Job> restock{job(301,JobType::Inbound,"TEMP-4")};
    fleet.begin({},0); fleet.begin(restock,0);
    require(fleet.trucks.empty(),"empty or inbound batch created an outbound truck");
    const std::vector<Job> jobs{
        job(200,JobType::Inbound,"TEMP-5"),job(201,JobType::Outbound,"TEMP-1"),
        job(202,JobType::Inbound,"TEMP-4"),job(203,JobType::Outbound,"TEMP-2"),
        job(204,JobType::Outbound,"TEMP-3")};
    fleet.begin(jobs,10);
    require(fleet.trucks.size()==1 && fleet.trucks[0].expected.size()==3
        && fleet.trucks[0].cargo.empty(),"outbound truck initial reservation count");
    Warehouse::Frame frame{};
    frame.jobProgress.resize(jobs.size());
    frame.jobProgress[0]=completed(true);
    frame.jobProgress[2]=completed(true);
    for(std::size_t index:{1u,3u,4u}) frame.jobProgress[index].status=JobStatus::Running;
    // Outbound Pick has removed inventory, but has not loaded the truck.
    fleet.update(frame,jobs,30);
    require(fleet.trucks[0].cargo.empty() && fleet.trucks[0].resolved.empty(),
        "picked or inbound cargo was counted as outbound loading");
    frame.jobProgress[1].inspected=true;
    frame.jobProgress[1].inspectionPassed=true;
    fleet.update(frame,jobs,35);
    require(fleet.trucks[0].cargo.empty() && fleet.trucks[0].departureTick<0,
        "passed inspection loaded outbound cargo before Drop");
    frame.jobProgress[1]=completed(true);
    fleet.update(frame,jobs,40);
    require(fleet.trucks[0].cargo==std::vector<std::string>{"TEMP-1"}
        && fleet.trucks[0].resolved.size()==1,"successful outbound Drop did not load its SKU");
    fleet.update(frame,jobs,40);
    require(fleet.trucks[0].cargo.size()==1 && fleet.trucks[0].resolved.size()==1,
        "repeated snapshot duplicated outbound cargo");
    frame.jobProgress[3]=completed(false);
    fleet.update(frame,jobs,41);
    require(fleet.trucks[0].cargo.size()==1 && fleet.trucks[0].resolved.size()==2
        && fleet.trucks[0].departureTick<0,"rejected cargo loaded or truck departed with pending work");
    frame.jobProgress[4]=completed(true);
    fleet.update(frame,jobs,42);
    require(fleet.trucks[0].departureTick<0 && outboundTruckRemaining(fleet.trucks[0])==1,
        "truck departed before replacement arrived");
    const std::vector<Job> retry{job(205,JobType::Outbound,"TEMP-2")};
    fleet.begin(restock,42,true); fleet.begin(retry,42,true);
    require(fleet.trucks.size()==1 && fleet.trucks[0].startTick==10 && fleet.trucks[0].orderId==1,
        "replacement changed original truck or restarted arrival");
    Warehouse::Frame retryFrame{}; retryFrame.jobProgress={completed(true)};
    fleet.update(retryFrame,retry,42); fleet.update(retryFrame,retry,42);
    const std::vector<std::string> loaded{"TEMP-1","TEMP-3","TEMP-2"};
    require(fleet.trucks[0].cargo==loaded && fleet.trucks[0].resolved.size()==4
        && fleet.trucks[0].departureTick==48,"replacement cargo was duplicated or not loaded on original truck");
    fleet.update(frame,jobs,43);
    require(fleet.trucks[0].cargo==loaded && fleet.trucks[0].departureTick==48,
        "repeated completion changed cargo or postponed departure");

    // finishBatch can replace jobs immediately, without drawing the map first.
    fleet.begin(restock,43);
    Warehouse::Frame replacement{};
    replacement.jobProgress={completed(true)};
    fleet.update(replacement,restock,43);
    require(fleet.trucks.size()==1 && fleet.trucks[0].cargo==loaded
        && fleet.trucks[0].departureTick==48,"automatic restock erased departing outbound truck");
    const std::vector<Job> nextJobs{job(401,JobType::Outbound,"TEMP-5")};
    fleet.begin(nextJobs,44);
    require(fleet.trucks.size()==2 && fleet.trucks[0].cargo==loaded
        && fleet.trucks[1].cargo.empty(),"next outbound batch erased or reused departing cargo");
    replacement.jobProgress={JobProgress{}};
    fleet.update(replacement,nextJobs,44);
    require(fleet.trucks[0].cargo==loaded && fleet.trucks[1].resolved.empty(),
        "replacement job indices contaminated outbound truck state");
    replacement.jobProgress={completed(true)};
    fleet.update(replacement,nextJobs,45);
    require(fleet.trucks[1].cargo==std::vector<std::string>{"TEMP-5"}
        && fleet.trucks[1].departureTick==74,"early completion skipped arrival and loading dwell");
    require(outboundTruckX(46,fleet.trucks[1])>35.f && outboundTruckX(46,fleet.trucks[1])<748.f,
        "early outbound completion teleported arriving truck");
    // Update without any render calls models hidden map tabs and idle ticks.
    fleet.update(replacement,nextJobs,60);
    require(fleet.trucks.size()==2 && outboundTruckX(60,fleet.trucks[0])==892.f,
        "departing outbound truck disappeared before leaving the map");
    fleet.update(replacement,nextJobs,61);
    require(fleet.trucks.size()==1 && fleet.trucks[0].cargo==std::vector<std::string>{"TEMP-5"},
        "departed outbound truck was retained or removed the next truck");
    fleet.update(replacement,nextJobs,87);
    require(fleet.trucks.empty(),"outbound truck remained after leaving the map");

    OutboundTruckFleet rejected;
    const std::vector<Job> rejectedJobs{
        job(501,JobType::Outbound,"TEMP-1"),job(502,JobType::Outbound,"TEMP-2")};
    rejected.begin(rejectedJobs,6);
    Warehouse::Frame rejectedFrame{};
    rejectedFrame.jobProgress={completed(false),completed(false)};
    rejected.update(rejectedFrame,rejectedJobs,7);
    require(rejected.trucks.size()==1 && rejected.trucks[0].cargo.empty()
        && rejected.trucks[0].resolved.size()==2 && rejected.trucks[0].departureTick<0,
        "all-rejected outbound truck departed empty");
    rejected.update(rejectedFrame,rejectedJobs,49);
    require(rejected.trucks.size()==1 && outboundTruckRemaining(rejected.trucks[0])==2,
        "original truck disappeared while waiting for restock");
    const std::vector<Job> rejectedRetry{job(503,JobType::Outbound,"TEMP-1"),job(504,JobType::Outbound,"TEMP-2")};
    rejected.begin(rejectedRetry,50,true); rejected.update(rejectedFrame,rejectedRetry,51);
    require(rejected.trucks.size()==1 && rejected.trucks[0].departureTick<0 && outboundTruckRemaining(rejected.trucks[0])==2,
        "repeated rejection released original truck");
    const std::vector<Job> acceptedRetry{job(505,JobType::Outbound,"TEMP-1"),job(506,JobType::Outbound,"TEMP-2")};
    rejected.begin(acceptedRetry,60,true); rejectedFrame.jobProgress={completed(true),completed(true)};
    rejected.update(rejectedFrame,acceptedRetry,60);
    require(rejected.trucks.size()==1 && rejected.trucks[0].departureTick==66 && rejected.trucks[0].cargo.size()==2,
        "fully replenished original truck failed to depart");
    rejected.update(rejectedFrame,acceptedRetry,79);
    require(rejected.trucks.empty(),"replenished truck stayed past road end");

    OutboundTruckFleet bulk;
    std::vector<Job> bulkJobs;
    for(std::size_t id=601;id<618;++id) bulkJobs.push_back(job(id,JobType::Outbound,"TEMP-3"));
    Warehouse::Frame bulkFrame{};
    bulkFrame.jobProgress.assign(bulkJobs.size(),completed(true));
    bulk.begin(bulkJobs,0); bulk.update(bulkFrame,bulkJobs,30);
    bulk.update(bulkFrame,bulkJobs,31);
    require(bulk.trucks.size()==1 && bulk.trucks[0].expected.size()==17
        && bulk.trucks[0].resolved.size()==17 && bulk.trucks[0].cargo.size()==17
        && bulk.trucks[0].departureTick==36,"outbound cargo total was capped at rendered capacity or duplicated");
    int cargoBoxes=0;
    std::string bulkLabel;
    drawOutboundTrucks(bulk,31,
        [&](float,float,float width,float height,sf::Color) {
            if(width==7 && height==7) ++cargoBoxes;
        },
        [&](float,float,const std::string& text,unsigned,sf::Color) { bulkLabel=text; },
        [](float,float,float,sf::Color) {});
    require(cargoBoxes==12 && bulkLabel.find("17")!=std::string::npos
        && bulk.trucks[0].cargo.size()==17 && bulk.trucks[0].departureTick==36,
        "outbound truck render changed state or hid the true cargo total");
}
