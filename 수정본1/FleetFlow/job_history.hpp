#pragma once
#include "engine.hpp"
#include <ctime>
#include <iomanip>

struct CompletedJob {
    std::string itemName, sku, location, completedAt;
    JobType type=JobType::Inbound;
    int quantity=1, robotId=0;
    bool inspected=false;
    bool inspectionPassed=true;
    std::size_t jobId=0;
};

struct JobPerformance {
    int inbound=0, outbound=0, inspected=0, failed=0;
    long long quantity=0;
    std::array<int,4> robots{};
};

class JobHistory {
public:
    std::vector<CompletedJob> records;
    void add(const Job& job,const JobProgress& progress) {
        auto now=std::time(nullptr); std::tm local{}; localtime_s(&local,&now);
        std::ostringstream stamp; stamp<<std::put_time(&local,"%Y-%m-%d %H:%M:%S");
        records.push_back({job.itemId,job.sku,job.storage.shelf+"-"+std::to_string(job.storage.slot),
            stamp.str(),job.type,1,progress.robotId,progress.inspected,progress.inspectionPassed,job.jobId});
    }
    JobPerformance performance() const {
        JobPerformance result;
        for(const auto& record:records) {
            if(record.type==JobType::Inbound) ++result.inbound; else ++result.outbound;
            result.quantity+=record.quantity;
            if(record.inspected) ++result.inspected;
            if(record.inspected && !record.inspectionPassed) ++result.failed;
            if(record.robotId>=1 && record.robotId<=4) ++result.robots[record.robotId-1];
        }
        return result;
    }
};

struct CurrentJob { Job job; JobProgress progress; };
inline std::vector<CurrentJob> currentJobs(const Warehouse::Frame& frame,
    const std::vector<Job>& queued,const std::vector<Job>& scheduled,bool running) {
    std::vector<CurrentJob> result;
    if(running && frame.jobProgress.size()==scheduled.size()) {
        for(std::size_t j=0;j<scheduled.size();++j)
            if(frame.jobProgress[j].status!=JobStatus::Completed)
                result.push_back({scheduled[j],frame.jobProgress[j]});
    } else if(!running) {
        for(const auto& job:queued) result.push_back({job,{}});
    }
    return result;
}

inline std::string jobNumber(std::size_t id) {
    std::ostringstream out; out<<"JOB-"<<std::setfill('0')<<std::setw(3)<<id; return out.str();
}
inline std::string inspectionText(JobType,bool inspected,bool passed=true) {
    if(!inspected) return "검수 대기";
    return passed?"통과":"불통과";
}

inline void jobHistorySelfTest() {
    JobHistory history;
    Job inbound{JobType::Inbound,"BOX",{},{},{"A1",1},{},{},"TEMP-1",7};
    JobProgress done{JobStatus::Completed,2,10,20,true,true};
    history.add(inbound,done);
    Job outbound=inbound; outbound.type=JobType::Outbound; outbound.jobId=8;
    done.robotId=3; done.inspectionPassed=false; history.add(outbound,done);
    const auto performance=history.performance();
    require(history.records.size()==2 && performance.inbound==1 && performance.outbound==1,
        "job history completion records");
    require(performance.inspected==2 && performance.failed==1 && performance.robots[1]==1 && performance.robots[2]==1,
        "job history performance");
    require(jobNumber(7)=="JOB-007" && inspectionText(JobType::Inbound,false)=="검수 대기"
        && inspectionText(JobType::Outbound,true,false)=="불통과",
        "job history display values");
}
