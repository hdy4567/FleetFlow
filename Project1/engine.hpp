#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
#include <chrono>
#include <thread>
#include <iomanip>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

// C++17, 외부 라이브러리 없이 동작하는 격자 창고 시뮬레이터.
struct Position {
    int x = 0, y = 0;
    bool operator==(const Position& p) const { return x == p.x && y == p.y; }
    bool operator!=(const Position& p) const { return !(*this == p); }
    bool operator<(const Position& p) const {
        return std::tie(x, y) < std::tie(p.x, p.y);
    }
};
std::ostream& operator<<(std::ostream& out, Position p) {
    return out << '(' << p.x << ',' << p.y << ')';
}
int distance(Position a, Position b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}
// 입구(y=23)부터 시설 안쪽까지 하나의 배타적 작업 구역으로 취급한다.
// 충전장은 네 대의 전용 주차 공간이므로 제외한다.
int facility(Position p) {
    if (p.y < 23 || p.y > 25) return -1;
    if (p.x >= 11 && p.x <= 19) return 0;
    if (p.x >= 21 && p.x <= 30) return 1;
    if (p.x >= 32 && p.x <= 39) return 2;
    return -1;
}
Position waitingBay(int zone, int robotId) {
    const std::array<int, 3> centers{12, 25, 36};
    return {centers.at(zone) - 2 + robotId - 1, 21};
}

class Grid {
public:
    int width = 41, height = 27;
    std::set<Position> walls;
    Grid() {
        for (int x = 0; x < width; ++x) { walls.insert({x, 0}); walls.insert({x, height - 1}); }
        for (int y = 0; y < height; ++y) { walls.insert({0, y}); walls.insert({width - 1, y}); }
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 5; ++col)
                for (int y = 2 + row * 5; y < 5 + row * 5; ++y)
                    for (int x = 3 + col * 7; x < 8 + col * 7; ++x)
                        walls.insert({x, y});
        // 하단 시설 구역 경계. 네 출입구로 상부 창고와 연결한다.
        for (int x = 1; x < width - 1; ++x)
            if (std::abs(x-3)>1 && std::abs(x-12)>1 && std::abs(x-25)>1 && std::abs(x-36)>1)
                walls.insert({x, 23});
        for (int x : {10, 20, 31})
            for (int y = 24; y <= 25; ++y) walls.insert({x, y});
    }
    bool walkable(Position p) const {
        return p.x >= 0 && p.y >= 0 && p.x < width && p.y < height
            && walls.count(p) == 0;
    }
};

struct Storage {
    std::string shelf;
    int slot = 1;
    bool operator==(const Storage& other) const { return shelf == other.shelf && slot == other.slot; }
};
Position accessPoint(const Storage& storage) {
    if (storage.shelf.size() != 2 || storage.shelf[0] < 'A' || storage.shelf[0] > 'E'
        || storage.shelf[1] < '1' || storage.shelf[1] > '4' || storage.slot < 1 || storage.slot > 5)
        throw std::runtime_error("Storage must be A1..E4 and slot 1..5.");
    return {3 + (storage.shelf[0] - 'A') * 7 + storage.slot - 1,
            5 + (storage.shelf[1] - '1') * 5};
}
struct Item {
    std::string id;
    Storage storage;
};
enum class JobType { Inbound, Outbound };
enum class Action { Pick, Drop, Inspect, Charge, Queue };
struct Stop { Position position; Action action; };
struct Job {
    JobType type;
    std::string itemId;
    Position pickup, dropoff;
    Storage storage;
    std::vector<Stop> stops;
    std::vector<std::size_t> owners;
};

// phase는 완료한 서비스 단계 수. 반복 검수/충전 단계는 연속 정차한다.
struct Step {
    Position position;
    int phase = 0;
};
using Path = std::vector<Step>;

class Robot {
public:
    int id;
    Position home, position;
    std::optional<std::string> carrying;
    Robot(int number, Position parking)
        : id(number), home(parking), position(parking) {}
};

// vertex[t]: 시각 t에 점유되는 칸.
// edge[t]: t -> t+1 사이 이동. 반대 방향 간선 예약은 정면 충돌이다.
class Reservations {
    using Edge = std::pair<Position, Position>;
    std::vector<std::set<Position>> vertex;
    std::vector<std::set<Edge>> edge;
    std::vector<std::set<int>> zones;
public:
    int horizon;
    explicit Reservations(int limit)
        : vertex(limit + 1), edge(limit + 1), zones(limit + 1), horizon(limit) {}
    bool zoneFree(int zone, int t) const {
        return zone < 0 || (t >= 0 && t < horizon && !zones[t].count(zone) && !zones[t+1].count(zone));
    }
    bool free(Position from, Position to, int t) const {
        return t >= 0 && t < horizon && !vertex[t + 1].count(to)
            && !edge[t].count({to, from}) && zoneFree(facility(to), t) && zoneFree(facility(from), t);
    }
    void reserve(const Path& path) {
        for (int t = 0; t <= horizon; ++t) {
            const int last = static_cast<int>(path.size()) - 1;
            Position p = path[std::min(t, last)].position;
            vertex[t].insert(p);
            if (facility(p) >= 0) zones[t].insert(facility(p));
            if (t < horizon) {
                Position q = path[std::min(t + 1, last)].position;
                edge[t].insert({p, q});
            }
        }
    }
};

class Planner {
    struct Node { Position p; int time, phase, parent; };
    using Key = std::tuple<int, int, int, int>;
public:
    // 시간과 작업 진행 단계를 상태에 포함하는 A*.
    // 상하좌우 이동 / 제자리 대기 / 서비스의 비용은 모두 1.
    static Path find(const Grid& grid, const Robot& robot, const Job& job,
                     const Reservations& reservations,
                     const std::set<Position>& otherHomes) {
        const auto& goals = job.stops;
        const int goalCount = static_cast<int>(goals.size());
        // 긴 연속 작업에서도 탐색량을 줄이도록 벽을 반영한 거리 하한을 사용한다.
        std::vector<std::vector<int>> distances(goalCount, std::vector<int>(grid.width*grid.height,1000000));
        auto cellIndex=[&](Position p) { return p.y*grid.width+p.x; };
        for(int k=0;k<goalCount;++k) {
            std::queue<Position> bfs;
            bfs.push(goals[k].position); distances[k][cellIndex(goals[k].position)]=0;
            while(!bfs.empty()) {
                Position p=bfs.front(); bfs.pop();
                for(Position d:std::array<Position,4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
                    Position q{p.x+d.x,p.y+d.y};
                    if(!grid.walkable(q) || otherHomes.count(q)) continue;
                    if(distances[k][cellIndex(q)]==1000000) {
                        distances[k][cellIndex(q)]=distances[k][cellIndex(p)]+1; bfs.push(q);
                    }
                }
            }
        }
        std::vector<int> suffix(goalCount,1);
        for(int k=goalCount-2;k>=0;--k)
            suffix[k]+=distances[k+1][cellIndex(goals[k].position)]+suffix[k+1];
        auto heuristic = [&](Position p, int phase) {
            return phase==goalCount ? 0 : distances[phase][cellIndex(p)]+suffix[phase];
        };
        std::vector<Node> nodes;
        std::set<Key> seen;
        using Entry = std::pair<int, int>; // f score, node index
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
        auto add = [&](Position p, int time, int phase, int parent) {
            if (!seen.insert({p.x, p.y, time, phase}).second) return;
            int index = static_cast<int>(nodes.size());
            nodes.push_back({p, time, phase, parent});
            open.push({time + heuristic(p, phase), index});
        };
        add(robot.position, 0, 0, -1);
        const std::array<Position, 5> moves{{{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
        while (!open.empty()) {
            int index = open.top().second;
            open.pop();
            const Node n = nodes[index];
            if (n.phase == goalCount) {
                Path result;
                for (int i = index; i != -1; i = nodes[i].parent)
                    result.push_back({nodes[i].p, nodes[i].phase});
                std::reverse(result.begin(), result.end());
                return result;
            }
            if (n.time >= reservations.horizon) continue;
            if (n.p == goals[n.phase].position && reservations.free(n.p, n.p, n.time))
                add(n.p, n.time + 1, n.phase + 1, index);
            // 검수/충전을 시작했다면 마지막 처리 틱까지 자리를 유지한다.
            bool processing = n.phase > 0
                && goals[n.phase - 1].action == goals[n.phase].action
                && goals[n.phase - 1].position == goals[n.phase].position
                && (goals[n.phase].action == Action::Inspect || goals[n.phase].action == Action::Charge);
            if (processing) continue;
            for (Position delta : moves) {
                Position next{n.p.x + delta.x, n.p.y + delta.y};
                if(next==robot.home && n.p!=robot.home && goals[n.phase].action!=Action::Charge) continue;
                const int targetZone = facility(goals[n.phase].position);
                // 대기 지점을 거친 뒤 구역이 사용 중이면 밖에서 정차한다.
                if (targetZone >= 0 && facility(n.p) < 0
                    && !reservations.zoneFree(targetZone, n.time) && next != n.p) continue;
                // 관련 없는 시설을 지름길이나 임시 대기실로 사용하지 않는다.
                if (facility(next) >= 0 && facility(next) != targetZone && facility(next) != facility(n.p)) continue;
                if (!grid.walkable(next) || otherHomes.count(next)) continue;
                if (reservations.free(n.p, next, n.time))
                    add(next, n.time + 1, n.phase, index);
            }
        }
        throw std::runtime_error("No route within time horizon; reduce batch or change layout.");
    }
};

class Warehouse {
    Grid grid;
    Position inbound{12, 25}, inspection{25, 25}, outbound{36, 25};
    std::vector<Robot> robots{{1, {2, 25}}, {2, {4, 25}}, {3, {6, 25}}, {4, {8, 25}}};
    std::map<std::string, Item> items;
    std::vector<Job> pending;
    int horizon = 400;
    bool animation = false;
    int completedInspections = 0;
    int completedShipments = 0;

    void checkId(const std::string& id) const {
        if (id.empty()) throw std::runtime_error("Item ID cannot be empty.");
        for (const auto& job : pending)
            if (job.itemId == id)
                throw std::runtime_error("One job per item in a batch is allowed.");
    }
public:
    struct Frame {
        std::vector<Robot> robots;
        std::map<std::string, Item> items;
        int inspected, shipped;
        std::size_t waitingJobs = 0, completedJobs = 0, totalJobs = 0;
        std::vector<std::size_t> waitingIndices;
    };
    std::vector<Frame> frames;
    Frame snapshot() const { return {robots, items, completedInspections, completedShipments}; }
    const std::vector<Job>& queue() const { return pending; }
    explicit Warehouse(bool animate = false, int timeLimit = 400)
        : horizon(timeLimit), animation(animate) {}
    int inspections() const { return completedInspections; }
    int shipments() const { return completedShipments; }
    void receive(const std::string& id, Storage storage) {
        checkId(id);
        if (items.count(id)) throw std::runtime_error("Item already exists.");
        Position location = accessPoint(storage);
        for (const auto& entry : items)
            if (entry.second.storage == storage)
                throw std::runtime_error("Storage location is occupied.");
        for (const auto& job : pending)
            if (job.type == JobType::Inbound && job.storage == storage)
                throw std::runtime_error("Storage location is already requested.");
        pending.push_back({JobType::Inbound, id, inbound, location, storage, {}});
    }
    void ship(const std::string& id) {
        checkId(id);
        auto it = items.find(id);
        if (it == items.end()) throw std::runtime_error("Item not found in inventory.");
        pending.push_back({JobType::Outbound, id, accessPoint(it->second.storage), outbound, it->second.storage, {}});
    }
    void clear() { pending.clear(); }
    bool contains(const std::string& id) const { return items.count(id) != 0; }
    std::size_t count() const { return items.size(); }

    // 모든 경로를 확보한 뒤 실행한다. 계획 실패 시 재고/로봇/대기 작업은 보존된다.
    void run(bool verbose = true) {
        if (pending.empty()) return;
        // 전체 실행은 임시 창고에서 검증한다. 중간 배치 실패도 원본을 변경하지 않는다.
        Warehouse candidate = *this;
        candidate.frames.clear();
        candidate.runBatch(verbose);
        *this=std::move(candidate);
    }
private:
    void runBatch(bool verbose) {
        if (pending.empty()) {
            if (verbose) std::cout << "No queued jobs.\n";
            return;
        }
        Reservations reservations(horizon * static_cast<int>((pending.size()+robots.size()-1)/robots.size()));
        std::vector<Job> jobs(pending.begin(),pending.begin()+std::min(pending.size(),robots.size()));
        std::vector<Path> paths(robots.size());
        for (std::size_t i = 0; i < robots.size(); ++i) {
            if (i >= pending.size()) {
                paths[i] = {{robots[i].home, 0}};
                continue;
            }
            std::set<Position> otherHomes;
            for (std::size_t j = 0; j < robots.size(); ++j)
                if (i != j) otherHomes.insert(robots[j].home);
            Job& job = jobs[i];
            auto append = [&](Position p, Action action, std::size_t owner) {
                job.stops.push_back({p,action}); job.owners.push_back(owner);
            };
            for(std::size_t task=i; task<pending.size(); task+=robots.size()) {
                const auto& current=pending[task];
                if(current.type==JobType::Inbound) append(waitingBay(0,robots[i].id),Action::Queue,task);
                append(current.pickup,Action::Pick,task);
                if(current.type==JobType::Outbound) {
                    append(waitingBay(1,robots[i].id),Action::Queue,task);
                    for(int tick=0;tick<5;++tick) append(inspection,Action::Inspect,task);
                    append(waitingBay(2,robots[i].id),Action::Queue,task);
                }
                append(current.dropoff,Action::Drop,task);
            }
            for (int tick = 0; tick < 3; ++tick)
                append(robots[i].home, Action::Charge, job.owners.back());
            paths[i] = Planner::find(grid, robots[i], job, reservations, otherHomes);
            reservations.reserve(paths[i]);
        }
        std::size_t duration = 0;
        for (const auto& path : paths) duration = std::max(duration, path.size() - 1);
        auto at = [&](std::size_t robot, std::size_t time) {
            return paths[robot][std::min(time, paths[robot].size() - 1)];
        };
        // 실행 전에 전체 타임라인의 칸 충돌과 자리 교환 충돌을 독립 검증한다.
        for (std::size_t t = 0; t <= duration; ++t) {
            for (std::size_t i = 0; i < robots.size(); ++i) {
                if (!grid.walkable(at(i, t).position))
                    throw std::logic_error("Path entered an obstacle.");
                if (t > 0 && distance(at(i, t - 1).position, at(i, t).position) > 1)
                    throw std::logic_error("Invalid movement.");
                if (t > 0 && i < jobs.size()) {
                    const auto previous = at(i, t - 1), current = at(i, t);
                    if (current.phase != previous.phase) {
                        if (current.phase != previous.phase + 1
                            || current.position != previous.position
                            || current.position != jobs[i].stops.at(previous.phase).position)
                            throw std::logic_error("Invalid service transition.");
                    }
                }
                for (std::size_t j = i + 1; j < robots.size(); ++j) {
                    int zone = facility(at(i, t).position);
                    if (zone >= 0 && (zone == facility(at(j, t).position)
                        || (t > 0 && zone == facility(at(j, t-1).position))))
                        throw std::logic_error("Facility must be empty before another robot enters.");
                    if (t > 0 && facility(at(j,t).position) >= 0
                        && facility(at(j,t).position) == facility(at(i,t-1).position))
                        throw std::logic_error("Facility exit clearance violated.");
                    if (at(i, t).position == at(j, t).position)
                        throw std::logic_error("Vertex collision.");
                    if (t > 0 && at(i, t - 1).position == at(j, t).position
                        && at(j, t - 1).position == at(i, t).position)
                        throw std::logic_error("Head-on collision.");
                }
            }
        }
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            if (paths[i].back().phase != static_cast<int>(jobs[i].stops.size())
                || paths[i].back().position != robots[i].home)
                throw std::logic_error("Incomplete job.");
            for (std::size_t t = 1; t < paths[i].size(); ++t) {
                int phase = paths[i][t - 1].phase;
                if (phase > 0 && phase < static_cast<int>(jobs[i].stops.size())) {
                    const auto& previous = jobs[i].stops[phase - 1];
                    const auto& next = jobs[i].stops[phase];
                    if (previous.action == next.action && previous.position == next.position
                        && (next.action == Action::Inspect || next.action == Action::Charge)
                        && (paths[i][t].phase != phase + 1 || paths[i][t].position != next.position))
                        throw std::logic_error("Interrupted processing.");
                }
            }
        }
        frames.clear();
        std::vector<bool> started(pending.size(),false);
        for(std::size_t i=0;i<jobs.size();++i) started[i]=true;
        std::size_t finished=0;
        auto progress=[&] {
            auto& f=frames.back();
            f.totalJobs=pending.size(); f.completedJobs=finished;
            for(std::size_t j=0;j<started.size();++j) if(!started[j]) f.waitingIndices.push_back(j);
            f.waitingJobs=f.waitingIndices.size();
        };
        frames.push_back(snapshot());
        progress();
        for (std::size_t t = 1; t <= duration; ++t) {
            if (verbose && !animation) std::cout << "t=" << t;
            for (std::size_t i = 0; i < robots.size(); ++i) {
                Step previous = at(i, t - 1), now = at(i, t);
                Robot& robot = robots[i];
                robot.position = now.position;
                if (i < pending.size() && now.phase != previous.phase) {
                    std::size_t owner=jobs[i].owners[previous.phase];
                    const Job& job = pending[owner];
                    Action action = jobs[i].stops[previous.phase].action;
                    if (action == Action::Pick) {
                        robot.carrying = job.itemId;
                        if (job.type == JobType::Outbound) items.erase(job.itemId);
                    } else if (action == Action::Drop) {
                        if (job.type == JobType::Inbound)
                            items.emplace(job.itemId, Item{job.itemId, job.storage});
                        else ++completedShipments;
                        robot.carrying.reset();
                        ++finished;
                        if(owner+robots.size()<pending.size()) started[owner+robots.size()]=true;
                    } else if (action == Action::Inspect && jobs[i].stops[now.phase].action != Action::Inspect) {
                        ++completedInspections;
                    }
                }
                if (verbose && !animation) {
                    std::cout << " | R" << robot.id << robot.position;
                    if (robot.carrying) std::cout << '[' << *robot.carrying << ']';
                    if (i < jobs.size() && now.phase != previous.phase) {
                        Action action = jobs[i].stops[previous.phase].action;
                        std::cout << ':' << (action == Action::Pick ? "PICK" : action == Action::Drop ? "DROP"
                                             : action == Action::Inspect ? "INSPECT" : "CHARGE");
                    }
                }
            }
            frames.push_back(snapshot());
            progress();
            if (verbose && !animation) std::cout << '\n';
            if (verbose && animation) {
                std::cout << "\x1b[2J\x1b[H" << "WAREHOUSE SIMULATION - tick " << t << '/' << duration << '\n';
                showMap();
                for (std::size_t i = 0; i < robots.size(); ++i) {
                    const auto step = at(i, t);
                    std::cout << "R" << robots[i].id << ' ' << robots[i].position << "  ";
                    if (i >= jobs.size() || step.phase == static_cast<int>(jobs[i].stops.size()))
                        std::cout << "READY";
                    else {
                        Action next = jobs[i].stops[step.phase].action;
                        std::cout << (next == Action::Pick ? "PICKUP" : next == Action::Drop ? "DELIVERY"
                                     : next == Action::Inspect ? "PACK / INSPECT" : "RETURN / CHARGE");
                    }
                    if (robots[i].carrying) std::cout << " carrying=" << *robots[i].carrying;
                    std::cout << '\n';
                }
                std::cout << std::flush;
                std::this_thread::sleep_for(std::chrono::milliseconds(90));
            }
        }
        if (verbose) std::cout << "Completed " << pending.size() << " jobs in "
                               << duration << " ticks. All robots returned and charged.\n";
        pending.clear();
    }
public:
    void status() const {
        std::cout << "Inventory: " << items.size() << " items\n";
        for (const auto& entry : items)
            std::cout << "  " << entry.first << " at " << entry.second.storage.shelf
                      << " slot " << entry.second.storage.slot << '\n';
        std::cout << "Inspected: " << completedInspections << ", Shipped: " << completedShipments << '\n';
        std::cout << "Queued jobs: " << pending.size() << '\n';
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const Job& j = pending[i];
            std::cout << "  R" << robots[i % robots.size()].id << ' '
                      << (j.type == JobType::Inbound ? "IN " : "OUT ") << j.itemId
                      << ' ' << j.pickup << " -> " << j.dropoff << '\n';
        }
    }
    void showMap() const {
        std::vector<std::string> rows(grid.height, std::string(grid.width, '.'));
        for (Position p : grid.walls) rows[p.y][p.x] = '#';
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 5; ++col) {
                int x = 3 + col * 7, y = 2 + row * 5;
                rows[y + 1][x + 1] = char('A' + col);
                rows[y + 1][x + 2] = char('1' + row);
            }
        for (const auto& entry : items) {
            Position p = accessPoint(entry.second.storage);
            rows[p.y - 1][p.x] = 'S';
        }
        rows[inbound.y][inbound.x] = 'I';
        rows[inspection.y][inspection.x] = 'P';
        rows[outbound.y][outbound.x] = 'O';
        for (const auto& r : robots) rows[r.home.y][r.home.x] = 'C';
        for (const auto& r : robots) rows[r.position.y][r.position.x] = char('0' + r.id);
        std::cout << "    ";
        for (int x = 0; x < grid.width; ++x) std::cout << x % 10;
        std::cout << '\n';
        for (int y = 0; y < grid.height; ++y) std::cout << std::setw(2) << y << "  " << rows[y] << '\n';
        std::cout << "# shelf/wall, S stored item, 1..4 robot\n"
                  << "C charging | I inbound | P packing/inspection | O outbound\n";
    }
};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST FAILED: " + message);
}
template<class F> void expectError(F action) {
    bool rejected = false;
    try { action(); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "invalid request was accepted");
}
void selfTest() {
    Warehouse w;
    expectError([&] { w.ship("missing"); });
    expectError([&] { w.receive("bad", {"F1", 1}); });
    expectError([&] { w.receive("bad", {"A0", 1}); });
    expectError([&] { w.receive("bad", {"A1", 6}); });
    w.receive("A", {"A1", 1});
    expectError([&] { w.receive("A", {"A2", 1}); });
    expectError([&] { w.receive("B", {"A1", 1}); });
    w.receive("B", {"A1", 2});
    w.receive("C", {"C3", 3});
    w.receive("D", {"E4", 5});
    require(w.queue().size()==4, "initial queue size");
    require(w.count() == 0, "queued inbound changed inventory");
    w.run(false);
    require(w.count() == 4, "inbound failed");
    bool waitedOutside = false;
    for (std::size_t t=1; t<w.frames.size(); ++t) {
        bool inboundBusy=false;
        for (const auto& robot:w.frames[t].robots) if (facility(robot.position)==0) inboundBusy=true;
        for (std::size_t r=0; r<w.frames[t].robots.size(); ++r)
            if (inboundBusy && w.frames[t].robots[r].position==waitingBay(0,static_cast<int>(r)+1)
                && w.frames[t-1].robots[r].position==w.frames[t].robots[r].position) waitedOutside=true;
    }
    require(waitedOutside, "robots did not wait outside occupied inbound facility");
    expectError([&] { w.receive("A", {"B2", 1}); });
    expectError([&] { w.receive("E", {"A1", 1}); });
    w.ship("A"); w.ship("B"); w.ship("C"); w.ship("D");
    w.run(false);
    require(w.count() == 0, "outbound failed");
    require(w.inspections() == 4 && w.shipments() == 4, "inspection stage skipped");
    w.receive("D", {"B2", 1}); w.clear(); w.run(false);
    require(!w.contains("D"), "clear failed");
    // 여러 위치/혼합 입출고를 반복하며 run()의 독립 충돌 검증도 수행한다.
    for (int i = 0; i < 20; ++i) {
        std::string shelf{char('A' + i % 5), char('1' + i / 5)};
        w.receive("X", {shelf, 1});
        w.receive("Y", {shelf, 3});
        w.receive("Z", {shelf, 5});
        w.run(false);
        w.ship("X"); w.ship("Z"); w.run(false);
        w.ship("Y"); w.receive("Q", {"B2", 2}); w.run(false);
        require(w.count() == 1 && w.contains("Q"), "mixed jobs failed");
        w.ship("Q"); w.run(false);
    }
    Reservations reservations(20);
    Reservations rooms(20);
    rooms.reserve({{{12,25},0},{{12,24},0},{{12,23},0},{{12,22},0}});
    require(!rooms.free({13,22},{13,23},0), "occupied facility admitted robot via another cell");
    require(!rooms.free({13,22},{13,23},2), "entry allowed while previous robot exits");
    require(rooms.free({13,22},{13,23},3), "empty facility remained locked");
    require(rooms.free({25,22},{25,23},0), "independent facility unnecessarily locked");
    Grid doors;
    Warehouse many;
    for(int i=0;i<13;++i)
        many.receive("M"+std::to_string(i), {std::string{'A',char('1'+i/5)},i%5+1});
    require(many.queue().size()==13, "queue must accept more than four jobs");
    many.run(false);
    require(many.count()==13 && many.queue().empty(), "queue did not drain");
    require(many.frames.front().waitingJobs==9 && many.frames.back().completedJobs==13,
            "queue progress incorrect");
    std::set<std::string> carried;
    for(const auto& f:many.frames) for(const auto& r:f.robots) if(r.carrying) {
        int index=std::stoi(r.carrying->substr(1));
        require(r.id==index%4+1,"round robin robot assignment incorrect");
        carried.insert(*r.carrying);
    }
    require(carried.size()==13,"job lost during batch transition");
    for(std::size_t r=0;r<4;++r) {
        std::size_t first=many.frames.size(),last=0;
        for(std::size_t t=0;t<many.frames.size();++t) if(many.frames[t].robots[r].carrying) {
            first=std::min(first,t); last=t;
        }
        for(std::size_t t=first;t<=last;++t)
            require(many.frames[t].robots[r].position!=many.frames[t].robots[r].home,
                    "robot returned home between queued jobs");
    }
    for(int i=0;i<13;++i) many.ship("M"+std::to_string(i));
    many.run(false);
    require(many.count()==0 && many.shipments()==13 && many.inspections()==13,"bulk outbound failed");
    for (int center : {3,12,25,36})
        for (int offset=-1; offset<=1; ++offset)
            require(doors.walkable({center+offset,23}), "entrance must be three cells wide");
    reservations.reserve({{{1, 0}, 0}, {{0, 0}, 0}});
    require(!reservations.free({0, 0}, {1, 0}, 0), "edge swap allowed");
    require(!reservations.free({0, 1}, {0, 0}, 0), "vertex collision allowed");
    Grid blocked;
    blocked.walls.insert({1, 2}); blocked.walls.insert({2, 1});
    expectError([&] {
        Job job{JobType::Inbound, "N", {3, 1}, {4, 1}, {"A1", 1}, {{{3, 1}, Action::Pick}}};
        Planner::find(blocked, Robot(1, {1, 1}), job, Reservations(20), {});
    });
    // 계획 실패 시 대기 작업이 사라지거나 재고가 생성되지 않아야 한다.
    Warehouse limited(false, 1);
    limited.receive("N", {"A1", 1});
    expectError([&] { limited.run(false); });
    require(limited.count() == 0, "failed plan mutated inventory");
    expectError([&] { limited.receive("N", {"A1", 2}); });
    limited.clear();
    limited.receive("N", {"A1", 2});
    // 20개 선반의 모든 작업 지점이 이동 가능하며 실제 선반과 분리되는지 검사.
    Grid layout;
    for (char col = 'A'; col <= 'E'; ++col)
        for (char row = '1'; row <= '4'; ++row)
            for (int slot = 1; slot <= 5; ++slot) {
                Position p = accessPoint({std::string{col, row}, slot});
                require(layout.walkable(p) && !layout.walkable({p.x, p.y - 1}), "shelf access invalid");
            }
    std::cout << "All self-tests passed.\n";
}
void demo(bool animate = false) {
    Warehouse w(animate);
    w.showMap();
    w.receive("BOX_A", {"A1", 1});
    w.receive("BOX_B", {"B2", 3});
    w.receive("BOX_C", {"C3", 2});
    w.receive("BOX_D", {"E4", 5});
    w.run(); w.status(); w.showMap();
    w.ship("BOX_A"); w.ship("BOX_B"); w.ship("BOX_C"); w.ship("BOX_D");
    w.run(); w.status();
}
void help() {
    std::cout << "in ID SHELF SLOT : queue inbound, e.g. in BOX_A A1 3\n"
              << "out ID     : queue outbound\n"
              << "run        : drain all queued jobs automatically with four robots\n"
              << "status     : inventory and queue\n"
              << "map        : warehouse map\n"
              << "clear      : cancel queued jobs\n"
              << "help / quit\n";
}
int consoleMain(int argc, char** argv) {
    try {
#ifdef _WIN32
        HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (GetConsoleMode(output, &mode)) SetConsoleMode(output, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
        bool animate = false;
        if (argc > 1) {
            const std::string option = argv[1];
            if (option == "--test") { selfTest(); return 0; }
            if (option == "--demo") { demo(); return 0; }
            if (option == "--demo-animate") { demo(true); return 0; }
            if (option == "--animate") animate = true;
            else throw std::runtime_error("Use --demo, --demo-animate, --animate, --test, or no arguments.");
        }
        Warehouse warehouse(animate);
        help(); warehouse.showMap();
        std::string line;
        while (std::cout << "> " && std::getline(std::cin, line)) {
            std::istringstream input(line);
            std::string command, id, extra;
            input >> command;
            if (command.empty()) continue;
            try {
                if (command == "in") {
                    Storage storage;
                    if (!(input >> id >> storage.shelf >> storage.slot) || (input >> extra))
                        throw std::runtime_error("Usage: in ID SHELF SLOT (example: in BOX_A A1 3)");
                    warehouse.receive(id, storage);
                } else if (command == "out") {
                    if (!(input >> id) || (input >> extra))
                        throw std::runtime_error("Usage: out ID");
                    warehouse.ship(id);
                } else {
                    if (input >> extra) throw std::runtime_error("Unexpected argument.");
                    if (command == "run") warehouse.run();
                    else if (command == "status") warehouse.status();
                    else if (command == "map") warehouse.showMap();
                    else if (command == "clear") warehouse.clear();
                    else if (command == "help") help();
                    else if (command == "quit") break;
                    else throw std::runtime_error("Unknown command. Use help.");
                }
            } catch (const std::exception& e) {
                std::cout << "Error: " << e.what() << '\n';
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
