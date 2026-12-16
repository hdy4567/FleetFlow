#include "engine.hpp"
#include <SFML/Graphics.hpp>
#include <fstream>

// SFML 2.6.2: 엔진이 검증한 시간별 상태를 화면에서 일정 속도로 재생한다.
// 재생 중에는 작업 변경을 막아 화면과 재고 상태가 섞이지 않게 한다.
sf::String korean(const std::string& s) { return sf::String::fromUtf8(s.begin(), s.end()); }
int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--test") {
        try { selfTest(); return 0; }
        catch (const std::exception& e) { std::ofstream("test-error.txt") << e.what(); return 1; }
    }
    if (argc > 1 && std::string(argv[1]) == "--console") return consoleMain(1, argv);
    const bool uiTest = argc > 1 && std::string(argv[1]) == "--gui-test";
    const bool capture = uiTest || (argc > 1 && std::string(argv[1]) == "--capture");
    sf::RenderWindow window(sf::VideoMode(1280, 860), "Warehouse Robot | SFML", sf::Style::Titlebar | sf::Style::Close);
    if (capture) window.setVisible(false);
    window.setFramerateLimit(60);
    sf::RenderTexture canvas;
    if (!canvas.create(1280, 860)) return 1;
    sf::Font font;
    if (!font.loadFromFile("C:/Windows/Fonts/malgun.ttf")) {
        std::cerr << "Cannot load C:/Windows/Fonts/malgun.ttf\n";
        return 1;
    }
    const sf::Color ink(31, 48, 67), blue(40, 100, 222), muted(102, 120, 140);
    const std::array<sf::Color, 4> colors{{{30, 124, 231}, {225, 109, 47}, {145, 83, 206}, {24, 158, 128}}};
    auto rect = [&](float x, float y, float w, float h, sf::Color fill) {
        sf::RectangleShape shape({w, h}); shape.setPosition(x, y); shape.setFillColor(fill); canvas.draw(shape);
    };
    auto label = [&](float x, float y, const std::string& s, unsigned size = 16, sf::Color color = sf::Color(31,48,67)) {
        sf::Text t(korean(s), font, size); t.setPosition(x, y); t.setFillColor(color); canvas.draw(t);
    };
    constexpr float cell = 21, ox = 28, oy = 125;
    auto center = [&](Position p) { return sf::Vector2f(ox + (p.x + .5f) * cell, oy + (p.y + .5f) * cell); };
    Warehouse warehouse;
    Warehouse::Frame frame = warehouse.snapshot();
    Storage selected{"A1", 1};
    std::string message = "선반을 선택하고 입고를 예약하세요. 처음에는 [입고 예제]를 눌러 보세요.";
    int serial = 1, speedIndex = 2;
    const std::array<float, 5> speeds{.25f, .5f, 1.f, 2.f, 4.f};
    const std::array<std::string, 5> speedLabels{"0.25", "0.5", "1", "2", "4"};
    std::size_t cursor = 0;
    std::vector<Job> scheduledJobs;
    bool running = false, paused = false;
    float elapsed = 0;
    sf::Clock clock;
    struct Button { sf::FloatRect box; std::string text; int id; };
    std::vector<Button> buttons{
        {{934,235,146,40}, "선택 칸 입고", 1}, {{1090,235,160,40}, "선택 칸 출고", 2},
        {{934,286,146,40}, "작업 실행", 3}, {{1090,286,160,40}, "예약 취소", 4},
        {{934,337,146,40}, "입고 예제", 5}, {{1090,337,160,40}, "출고 예제", 6},
        {{934,390,146,40}, "일시정지 / 재개", 7}, {{1090,390,160,40}, "속도 변경", 8}};
    auto start = [&] {
        if (warehouse.queue().empty()) { message = "먼저 입고 또는 출고를 예약하세요."; return; }
        scheduledJobs=warehouse.queue();
        warehouse.run(false);
        cursor = 0; frame = warehouse.frames.front(); running = true; paused = false; elapsed = 0;
        message = "운반 중입니다. 검수 5틱, 충전 3틱을 포함해 충돌 없는 경로를 재생합니다.";
    };
    auto invoke = [&](int id) {
        try {
            if (id == 7) { if (running) paused = !paused; return; }
            if (id == 8) { speedIndex = (speedIndex + 1) % 5; return; }
            if (running) { message = "작업이 끝난 뒤 새 작업을 등록할 수 있습니다."; return; }
            if (id == 1) {
                warehouse.receive("BOX_" + std::to_string(serial++), selected);
                message = "입고 예약 완료. 다른 칸도 예약하거나 [작업 실행]을 누르세요.";
            } else if (id == 2) {
                std::string found;
                for (const auto& entry : frame.items) if (entry.second.storage == selected) found = entry.first;
                if (found.empty()) { message = "선택한 칸에는 출고할 물건이 없습니다."; return; }
                warehouse.ship(found); message = "출고 예약 완료. [작업 실행]을 누르세요.";
            } else if (id == 3) start();
            else if (id == 4) { warehouse.clear(); message = "대기 작업을 취소했습니다."; }
            else if (id == 5) {
                if (!warehouse.queue().empty()) { message = "대기 작업을 실행하거나 취소한 뒤 예제를 시작하세요."; return; }
                auto candidate = warehouse;
                for (int i=0;i<12;++i)
                    candidate.receive("BOX_" + std::to_string(serial++),
                                      {std::string{char('A'+i%4),char('1'+i%4)},i/4+1});
                warehouse = std::move(candidate); start();
            } else if (id == 6) {
                if (!warehouse.queue().empty()) { message = "대기 작업을 먼저 실행하거나 취소하세요."; return; }
                for (const auto& entry : frame.items) warehouse.ship(entry.first);
                start();
            }
        } catch (const std::exception&) {
            message = "예약 또는 경로 계획 실패: 사용 중인 칸이나 중복 작업을 확인하세요.";
        }
    };
    if (uiTest) {
        for (int expected : {3,4,0,1,2}) { invoke(8); require(speedIndex == expected, "GUI speed cycle"); }
        invoke(5);
        require(running && warehouse.count() == 12, "GUI inbound demo");
        invoke(7); require(paused, "GUI pause"); invoke(7); require(!paused, "GUI resume");
        frame = warehouse.frames.back(); running = false;
        invoke(6);
        require(running && warehouse.count() == 0 && warehouse.shipments() == 12, "GUI outbound demo");
        frame = warehouse.frames.back(); running = false;
        selected = {"D2", 4}; invoke(1);
        require(warehouse.queue().size() == 1, "GUI custom inbound queue");
        invoke(3); frame = warehouse.frames.back(); running = false;
        require(frame.items.size() == 1, "GUI custom inbound");
        invoke(2); invoke(3); frame = warehouse.frames.back(); running = false;
        require(frame.items.empty() && frame.shipped == 13 && frame.inspected == 13, "GUI custom outbound");
    } else if (capture) {
        invoke(5);
        cursor = std::min<std::size_t>(35, warehouse.frames.size() - 1);
        frame = warehouse.frames[cursor]; paused = true;
    }
    while (window.isOpen()) {
        float dt = std::min(clock.restart().asSeconds(), .1f);
        sf::Event event{};
        while (window.pollEvent(event)) {
            if (event.type == sf::Event::Closed) window.close();
            if (event.type == sf::Event::KeyPressed && event.key.code == sf::Keyboard::Space) invoke(7);
            if (event.type == sf::Event::MouseButtonPressed && event.mouseButton.button == sf::Mouse::Left) {
                sf::Vector2f mouse(float(event.mouseButton.x), float(event.mouseButton.y));
                for (const auto& button : buttons) if (button.box.contains(mouse)) invoke(button.id);
                for (int slot = 1; slot <= 5; ++slot)
                    if (sf::FloatRect(934.f + (slot - 1) * 62.f, 182, 54, 36).contains(mouse)) selected.slot = slot;
                for (int r = 0; r < 4; ++r) for (int c = 0; c < 5; ++c)
                    if (sf::FloatRect(ox + (3 + c * 7) * cell, oy + (2 + r * 5) * cell, 5 * cell, 3 * cell).contains(mouse))
                        selected.shelf = std::string{char('A' + c), char('1' + r)};
            }
        }
        if (running && !paused) {
            elapsed += dt * speeds[speedIndex];
            while (elapsed >= .12f && running) {
                elapsed -= .12f;
                if (cursor + 1 < warehouse.frames.size()) frame = warehouse.frames[++cursor];
                if (cursor + 1 == warehouse.frames.size()) {
                    running = false; message = "작업 완료. 모든 로봇이 충전 구역에 복귀했습니다.";
                }
            }
        }
        canvas.clear(sf::Color(238, 243, 249));
        rect(0,0,1280,95,sf::Color::White);
        label(28,17,"WAREHOUSE / 물류 로봇",28,ink);
        label(30,58,"A1–E4  ·  로봇 4대  ·  시간별 A* 경로 예약",16,muted);
        label(939,22,running ? (paused ? "일시정지" : "운반 중") : "작업 대기",22,blue);
        label(939,57,"재생 속도 " + speedLabels[speedIndex] + "×",16,muted);
        rect(20,112,878,592,sf::Color::White);
        // 시설 구역: 충전 / 입고 / 포장·검수 / 출고.
        rect(ox+cell,oy+24*cell,9*cell,2*cell,sf::Color(229,220,249));
        rect(ox+11*cell,oy+24*cell,9*cell,2*cell,sf::Color(213,232,254));
        rect(ox+21*cell,oy+24*cell,10*cell,2*cell,sf::Color(214,241,231));
        rect(ox+32*cell,oy+24*cell,8*cell,2*cell,sf::Color(255,236,211));
        for (int zone=0; zone<3; ++zone) {
            bool busy=false;
            for (const auto& r:frame.robots) if (facility(r.position)==zone) busy=true;
            int gate=std::array<int,3>{12,25,36}[zone];
            rect(ox+(gate-1)*cell,oy+23*cell,3*cell,cell,
                 busy?sf::Color(246,191,177):sf::Color(173,223,194));
            for (int id=1;id<=4;++id) {
                auto bay=waitingBay(zone,id);
                rect(ox+bay.x*cell+2,oy+bay.y*cell+2,17,17,sf::Color(241,227,183));
            }
        }
        Grid grid;
        for (Position p : grid.walls) {
            bool shelf = p.y >= 2 && p.y <= 19 && (p.y-2)%5 < 3 && p.x >= 3 && p.x <= 35 && (p.x-3)%7 < 5;
            if (!shelf) rect(ox+p.x*cell,oy+p.y*cell,cell,cell,sf::Color(86,104,124));
        }
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 5; ++c) {
            float x=ox+(3+c*7)*cell, y=oy+(2+r*5)*cell;
            std::string name{char('A'+c),char('1'+r)};
            rect(x-2,y-2,5*cell+4,3*cell+4,name==selected.shelf ? blue : sf::Color(199,213,228));
            rect(x,y,5*cell,3*cell,sf::Color(220,230,240));
            label(x+34,y+1,name,18);
            for (int slot=1;slot<=5;++slot) {
                bool occupied=false;
                for(const auto& entry:frame.items) if(entry.second.storage==Storage{name,slot}) occupied=true;
                rect(x+(slot-1)*cell+2,y+32,17,24,occupied ? sf::Color(228,165,73) : sf::Color(152,180,207));
                label(x+(slot-1)*cell+5,y+34,std::to_string(slot),12,sf::Color::White);
            }
        }
        for (std::size_t i=0;i<frame.robots.size();++i) {
            const auto& robot=frame.robots[i];
            auto p=center(robot.position);
            sf::CircleShape circle(9); circle.setOrigin(9,9); circle.setPosition(p); circle.setFillColor(colors[i]);
            circle.setOutlineThickness(2); circle.setOutlineColor(sf::Color::White); canvas.draw(circle);
            label(p.x-5,p.y-10,std::to_string(robot.id),13,sf::Color::White);
            if(robot.carrying) rect(p.x+4,p.y-15,9,9,sf::Color(234,170,72));
        }
        label(55,709,"충전",15); label(263,709,"입고",15); label(481,709,"포장 · 검수",15); label(730,709,"출고",15);
        rect(917,112,347,626,sf::Color::White);
        label(934,127,"선택 위치: " + selected.shelf + " / " + std::to_string(selected.slot) + "번 칸",20);
        for(int s=1;s<=5;++s) {
            rect(934.f+(s-1)*62.f,182,54,36,s==selected.slot?blue:sf::Color(232,238,246));
            label(954.f+(s-1)*62.f,187,std::to_string(s),17,s==selected.slot?sf::Color::White:ink);
        }
        for(const auto& b:buttons) {
            rect(b.box.left,b.box.top,b.box.width,b.box.height,b.id==3?blue:sf::Color(231,238,249));
            label(b.box.left+12,b.box.top+9,b.text,15,b.id==3?sf::Color::White:ink);
        }
        label(934,450,"재고 " + std::to_string(frame.items.size()) + "   검수 " + std::to_string(frame.inspected)
              + "   출고 " + std::to_string(frame.shipped),17);
        label(934,482,running ? "전체 " + std::to_string(frame.totalJobs) + " · 완료 " + std::to_string(frame.completedJobs)
              + " · 대기 " + std::to_string(frame.waitingJobs) : "대기 예약 " + std::to_string(warehouse.queue().size()),16,muted);
        int line=0;
        const auto& displayedJobs=running ? scheduledJobs : warehouse.queue();
        std::size_t waitingCount=running ? frame.waitingIndices.size() : displayedJobs.size();
        for(std::size_t j=0; j<waitingCount && line<3; ++j) {
            const auto& job=displayedJobs[running ? frame.waitingIndices[j] : j];
            label(934,510.f+line++*23.f,(job.type==JobType::Inbound?"입고 ":"출고 ")+job.itemId+"  "+job.storage.shelf+"-"+std::to_string(job.storage.slot),14);
        }
        if(waitingCount>3)
            label(934,579,"외 " + std::to_string(waitingCount-3) + "건 자동 처리 예정",14,muted);
        for(std::size_t i=0;i<frame.robots.size();++i) {
            const auto& r=frame.robots[i];
            bool waiting=running && cursor>0 && r.position==warehouse.frames[cursor-1].robots[i].position
                && facility(r.position)<0 && r.position!=r.home;
            label(934,612.f+float(i)*26.f,"R"+std::to_string(r.id)+"  "+(waiting?"구역 밖 대기":(r.carrying?"운반: "+*r.carrying:(r.position==r.home?"복귀 / 충전":"이동 / 대기"))),14,colors[i]);
        }
        label(28,757,message,17);
        label(28,798,"입구 초록 = 비어 있음 / 주황 = 사용 중  ·  노란 바닥 = 대기 위치  ·  SPACE 일시정지",15,muted);
        if(running) label(930,757,"시간 " + std::to_string(cursor)+" / "+std::to_string(warehouse.frames.size()-1),16,blue);
        canvas.display();
        window.clear();
        window.draw(sf::Sprite(canvas.getTexture()));
        window.display();
        if(capture) {
            canvas.getTexture().copyToImage().saveToFile("preview.png"); window.close();
        }
    }
    return 0;
}
