#include "engine.hpp"
#include "live.hpp"
#include "live_tests.hpp"
#include "outbound.hpp"
#include "job_history.hpp"
#include "person_control.hpp"
#include "quantity_input.hpp"
#include "replenishment.hpp"
#include "scene.hpp"
#include <future>
#include <SFML/Graphics.hpp>
#include <fstream>
#include <cstdio>

// SFML은 입력/그리기만 담당하고 LiveSimulation이 매 틱 이동과 재고를 갱신한다.
// 작업 도중에는 신규 예약을 막되 사람 이동·속도 변경·일시정지는 허용한다.
// 진입점: 테스트/콘솔 옵션을 먼저 처리한 뒤 기본 그래픽 시뮬레이터를 연다.
int main(int argc, char** argv) try {
    if(argc>1 && std::string(argv[1])=="--benchmark") {
        liveBenchmark(argc>2?argv[2]:"benchmark.txt"); return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "--test") {
        // 지난 실행의 성공/실패 파일을 제거해 오래된 결과와 혼동하지 않게 한다.
        std::remove("test-error.txt"); std::remove("test-result.txt");
        try { selfTest(); replenishmentSelfTest(); fleetflow::outboundSelfTest(); jobHistorySelfTest(); inboundVisualSelfTest(); personControlSelfTest(); quantityInputSelfTest(); RouteOverlay::selfTest(); liveSelfTest(); std::ofstream("test-result.txt") << "All engine, inbound, outbound, history, person control, quantity input, route overlay and live obstacle tests passed.\n"; return 0; }
        catch (const std::exception& e) { std::ofstream("test-error.txt") << e.what(); return 1; }
    }
    if (argc > 1 && std::string(argv[1]) == "--console") return consoleMain(1, argv);
    const bool uiTest = argc > 1 && std::string(argv[1]) == "--gui-test";
    if(uiTest) { std::remove("gui-error.txt"); std::remove("gui-test-result.txt"); }
    const bool quantityCapture=argc>1 && std::string(argv[1])=="--quantity-capture";
    const bool capture = uiTest || quantityCapture || (argc > 1 && std::string(argv[1]) == "--capture");
    // 고정 크기 창과 별도 캔버스를 사용해 일반 표시와 PNG 검증 화면을 동일하게 만든다.
    sf::RenderWindow window(sf::VideoMode(1280, 860), "FleetFlow | SFML", sf::Style::Titlebar | sf::Style::Close);
    if (capture) window.setVisible(false);
    window.setFramerateLimit(60);
    sf::RenderTexture canvas;
    if (!canvas.create(1280, 860)) return 1;
    WarehouseView view;
    constexpr float cell=WarehouseView::cell, ox=WarehouseView::ox, oy=WarehouseView::oy;
    Warehouse warehouse;
    LiveSimulation simulation(warehouse,uiTest ? 2026u : std::random_device{}());
    Scene scene;
    auto& frame=scene.frame;
    // SFML과 화면 상태는 주 스레드만 사용한다. 미래 작업이 완료되기 전 창고에 접근하지 않는다.
    std::future<void> work;
    struct Input { int button; Position direction; };
    std::deque<Input> inputs;
    QuantityInput quantityInput;
    auto publish=[&] {
        scene.frame=simulation.snapshot(); scene.fixed=simulation.fixed;
        scene.queue=warehouse.queue(); scene.moving=simulation.moving; scene.person=simulation.person;
        scene.ticks=simulation.ticks; scene.cooldown=simulation.cooldownTicks(); scene.waiting=simulation.waitingForRoute;
        scene.routes=simulation.remainingPaths();
        scene.activities=simulation.robotActivities();
    };
    publish();
    // 화면 선택/안내/속도는 UI 상태이며 실제 창고 상태와 구분해 관리한다.
    Storage selected{"A1", 1};
    std::string message = "선반을 선택하고 입고를 예약하세요. 처음에는 [입고 예제]를 눌러 보세요.";
    int serial = 1, speedIndex = 2, selectedProduct = 0, outboundQuantity = 1;
    fleetflow::OutboundManager outbound;
    const std::array<float, 5> speeds{.25f, .5f, 1.f, 2.f, 4.f};
    const std::array<std::string, 5> speedLabels{"0.25", "0.5", "1", "2", "4"};
    std::vector<Job> scheduledJobs;
    bool running = false, paused = false;
    int viewMode=0;
    std::size_t historyPage=0;
    JobHistory history;
    std::vector<bool> recorded;
    float elapsed = 0;
    PersonInputRepeater personInput;
    sf::Clock clock;
    struct Button { sf::FloatRect box; std::string text; int id; };
    std::vector<Button> buttons{
        {{934,178,55,40}, "-", 9}, {{1195,178,55,40}, "+", 10},
        {{934,229,146,40}, "선택 선반 입고", 1}, {{1090,229,160,40}, "선택 품목 출고", 2},
        {{934,280,146,40}, "작업 실행", 3}, {{1090,280,160,40}, "예약 취소", 4},
        {{934,331,146,40}, "입고 예제", 5}, {{1090,331,160,40}, "전체 출고 예제", 6},
        {{934,382,146,40}, "일시정지 / 재개", 7}, {{1090,382,160,40}, "속도 변경", 8}};
    auto syncHistory=[&] {
        if(frame.jobProgress.size()!=scheduledJobs.size() || recorded.size()!=scheduledJobs.size()) return;
        for(std::size_t j=0;j<scheduledJobs.size();++j)
            if(frame.jobProgress[j].status==JobStatus::Completed && !recorded[j]) {
                history.add(scheduledJobs[j],frame.jobProgress[j]); recorded[j]=true;
            }
    };
    // 예약 목록을 표시용으로 보존한 뒤 실시간 실행을 시작한다.
    auto start = [&] {
        if (warehouse.queue().empty()) { message = "먼저 입고 또는 출고를 예약하세요."; return; }
        scheduledJobs=warehouse.queue();
        scene.truck.startTick=simulation.ticks;
        scene.truck.departureTick=-1;
        scene.truck.cargoCount=static_cast<std::size_t>(std::count_if(scheduledJobs.begin(),scheduledJobs.end(),
            [](const Job& job){ return job.type==JobType::Inbound; }));
        simulation.begin();
        recorded.assign(scheduledJobs.size(),false);
        publish(); running = true; paused = false; elapsed = 0;
        message = "운반을 시작했습니다. 방향키/WASD로 작업자를 이동할 수 있습니다.";
    };
    // 방금 출고한 SKU만 검사한다. 재고가 1개 이하이면 5개가 되도록 입고를 만들고 즉시 실행한다.
    auto finishBatch = [&] {
        running = false;
        const auto failedInspections=std::count_if(frame.jobProgress.begin(),frame.jobProgress.end(),
            [](const JobProgress& progress){ return progress.inspected && !progress.inspectionPassed; });
        std::vector<RestockRule> rules;
        std::set<std::string> outboundSkus;
        for (const auto& job : scheduledJobs) {
            if (job.type != JobType::Outbound) continue;
            const std::string sku = job.sku.empty() ? job.itemId : job.sku;
            if (outboundSkus.insert(sku).second) rules.push_back({sku, 1, 5});
        }
        const auto replenished = replenishLowStock(warehouse, rules);
        if (!replenished.empty()) {
            const auto count = replenished.size();
            start();
            message = "재고 부족 감지: " + std::to_string(count)
                + "개 자동 입고를 시작했습니다. 이전 검수 불통과 " + std::to_string(failedInspections) + "건.";
            return true;
        }
        message = "작업 완료. 검수 불통과 " + std::to_string(failedInspections)
            + "건 · 모든 로봇이 충전 도크로 복귀했습니다.";
        return false;
    };
    // 버튼 ID를 입출고/예약/예제/정지/속도 기능에 연결한다.
    auto invoke = [&](int id) {
        try {
            if (id == 7) { paused = !paused; return; }
            if (id == 8) { speedIndex = (speedIndex + 1) % 5; return; }
            if(work.valid()) { inputs.push_back({id,{}}); return; }
            if (running) { message = "작업이 끝난 뒤 새 작업을 등록할 수 있습니다."; return; }
            if(id==9) { outboundQuantity=std::max(1,outboundQuantity-1); }
            else if(id==10) { outboundQuantity=std::min(QuantityInput::maximum,outboundQuantity+1); }
            else if (id == 1) {
                std::vector<InboundRequest> requests;
                const auto state=warehouse.snapshot();
                int nextSerial=serial;
                for(int slot=1;slot<=5 && int(requests.size())<outboundQuantity;++slot) {
                    Storage location{selected.shelf,slot};
                    const bool occupied=std::any_of(state.items.begin(),state.items.end(),
                        [&](const auto& entry){return entry.second.storage==location;});
                    const bool reserved=std::any_of(warehouse.queue().begin(),warehouse.queue().end(),
                        [&](const Job& job){return job.type==JobType::Inbound && job.storage==location;});
                    if(!occupied && !reserved) requests.push_back({"BOX_"+std::to_string(nextSerial++),location,
                        inboundProducts()[selectedProduct].sku});
                }
                if(int(requests.size())<outboundQuantity) {
                    message="선택한 선반의 빈 칸이 부족합니다."; return;
                }
                warehouse.receiveBatch(requests); serial=nextSerial;
                message = inboundProducts()[selectedProduct].name+" "+std::to_string(outboundQuantity)
                    +"개 입고 예약 완료.";
            } else if (id == 2) {
                const auto& product=inboundProducts()[selectedProduct];
                if(outbound.availableQuantity(warehouse,product.sku)<static_cast<std::size_t>(outboundQuantity)) {
                    message="출고 가능 수량이 부족합니다. 재고와 기존 예약을 확인하세요."; return;
                }
                const auto request=outbound.createRequest(warehouse,product.sku,outboundQuantity);
                message=product.name+" "+std::to_string(request.quantity)+"개 출고 예약 완료.";
            } else if (id == 3) start();
            else if (id == 4) { warehouse.clear(); message = "대기 작업을 취소했습니다."; }
            else if (id == 5) {
                if (!warehouse.queue().empty()) { message = "대기 작업을 실행하거나 취소한 뒤 예제를 시작하세요."; return; }
                auto candidate = warehouse;
                std::vector<InboundRequest> requests;
                for(int i=0;i<15;++i)
                    requests.push_back({"BOX_"+std::to_string(serial++),
                        {std::string{char('A'+i%5),'1'},i/5+1},
                        inboundProducts()[i%inboundProducts().size()].sku});
                candidate.receiveBatch(requests);
                warehouse = std::move(candidate); start();
            } else if (id == 6) {
                if (!warehouse.queue().empty()) { message = "대기 작업을 먼저 실행하거나 취소하세요."; return; }
                for (const auto& entry : frame.items) warehouse.ship(entry.first);
                start();
            }
        } catch (const std::exception&) {
            message = "예약 또는 경로 계획 실패: 사용 중인 칸이나 중복 작업을 확인하세요.";
        }
        publish();
    };
    if (uiTest) {
        // 대기 중 환경 틱이 반복되어도 오른쪽 위 제목의 픽셀은 변하지 않아야 한다.
        view.draw(canvas,scene,selected,selectedProduct,outboundQuantity,scheduledJobs,false,false,1,"1",message,1.f/60,viewMode,historyPage,history);
        canvas.display();
        const auto idleTitle=canvas.getTexture().copyToImage();
        for(int sample=0;sample<12;++sample) {
            simulation.tick(); publish();
            view.draw(canvas,scene,selected,selectedProduct,outboundQuantity,scheduledJobs,false,false,1,"1",message,1.f/60,viewMode,historyPage,history);
            canvas.display();
            const auto current=canvas.getTexture().copyToImage();
            for(unsigned y=56;y<90;++y) for(unsigned x=934;x<1250;++x)
                require(current.getPixel(x,y)==idleTitle.getPixel(x,y),"Idle title flicker regression");
        }
        // 실제 비동기 틱 실행 중에도 이전 스냅샷을 계속 렌더링하는 경로를 검증한다.
        std::vector<double> renderTimes;
        auto finish = [&] {
            int batches=0;
            do {
                int limit=0;
                while(simulation.running() && ++limit<6000) {
                    work=std::async(std::launch::async,[&simulation] { simulation.tick(); });
                    do {
                        auto begin=std::chrono::steady_clock::now();
                        view.draw(canvas,scene,selected,selectedProduct,outboundQuantity,scheduledJobs,true,false,4,"4",message,1.f/60,viewMode,historyPage,history);
                        canvas.display();
                        renderTimes.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
                    } while(work.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready);
                    work.get(); publish(); syncHistory();
                }
                require(!simulation.running(),"GUI live completion timeout");
                frame=simulation.snapshot();
            } while(finishBatch() && ++batches<4);
            require(!running,"GUI automatic replenishment loop");
        };
        for (int expected : {3,4,0,1,2}) { invoke(8); require(speedIndex == expected, "GUI speed cycle"); }
        invoke(5);
        require(running && warehouse.count() == 0, "GUI inbound must not commit early");
        invoke(7); require(paused, "GUI pause"); invoke(7); require(!paused, "GUI resume");
        finish();
        auto initialPerformance=history.performance();
        require(history.records.size()==15 && initialPerformance.inspected==15
            && warehouse.count()==15-initialPerformance.failed,"GUI inbound inspection rejection");
        int richestProduct=0;
        for(int product=1;product<int(inboundProducts().size());++product)
            if(stockOfSku(warehouse,inboundProducts()[product].sku)>stockOfSku(warehouse,inboundProducts()[richestProduct].sku))
                richestProduct=product;
        selectedProduct=richestProduct;
        invoke(10); invoke(2);
        require(warehouse.queue().size()==2,"GUI SKU quantity outbound reservation");
        require(fleetflow::outboundLocations(warehouse.queue(),frame).size()==2,"GUI outbound target locations");
        invoke(2); require(warehouse.queue().size()==2,"GUI outbound over-reservation");
        invoke(4); require(warehouse.queue().empty(),"GUI outbound reservation cancellation");
        const auto fullOutboundJobs=warehouse.count();
        invoke(6);
        finish();
        require(warehouse.count()<=25 && warehouse.shipments()<=int(fullOutboundJobs)
            && history.records.size()>15+fullOutboundJobs,"GUI outbound rejection or auto replenishment");
        bool foundShelf=false;
        const auto stateBeforeCustom=warehouse.snapshot();
        for(int row=0;row<4 && !foundShelf;++row) for(int column=0;column<5 && !foundShelf;++column) {
            const std::string shelf{char('A'+column),char('1'+row)};
            int occupied=0;
            for(const auto& item:stateBeforeCustom.items) occupied+=item.second.storage.shelf==shelf?1:0;
            if(occupied<=3) { selected={shelf,1}; foundShelf=true; }
        }
        require(foundShelf,"GUI custom inbound needs two empty shelf slots");
        const auto historyBeforeCustom=history.records.size();
        invoke(1);
        require(warehouse.queue().size() == 2, "GUI custom inbound queue");
        invoke(3); finish();
        require(history.records.size()==historyBeforeCustom+2,"GUI custom inbound completion");
        richestProduct=0;
        for(int product=1;product<int(inboundProducts().size());++product)
            if(stockOfSku(warehouse,inboundProducts()[product].sku)>stockOfSku(warehouse,inboundProducts()[richestProduct].sku))
                richestProduct=product;
        selectedProduct=richestProduct;
        require(stockOfSku(warehouse,inboundProducts()[selectedProduct].sku)>=2,"GUI custom outbound stock");
        const auto historyBeforeCustomOutbound=history.records.size();
        invoke(2); require(warehouse.queue().size()==2,"GUI custom outbound queue"); invoke(3); finish();
        require(history.records.size()==historyBeforeCustomOutbound+2,"GUI custom outbound completion");
        const auto performance=history.performance();
        const auto passedOutbound=std::count_if(history.records.begin(),history.records.end(),[](const CompletedJob& job){
            return job.type==JobType::Outbound && job.inspectionPassed;
        });
        require(performance.inbound+performance.outbound==int(history.records.size())
            && performance.inspected==int(history.records.size()) && performance.failed==int(simulation.rejected.size())
            && frame.inspected==performance.inspected && frame.shipped==int(passedOutbound),
            "GUI job history performance");
        viewMode=2;
        std::sort(renderTimes.begin(),renderTimes.end());
        std::ofstream("gui-test-result.txt") << "Idle title stability and async GUI inbound/outbound, pause, speed and inventory tests passed.\n"
            << "render_samples=" << renderTimes.size() << " p95_ms=" << renderTimes[renderTimes.size()*95/100]
            << " max_ms=" << renderTimes.back() << '\n';
        publish();
    } else if(quantityCapture) {
        quantityInput.begin(); quantityInput.handleUnicode('1',outboundQuantity); quantityInput.handleUnicode('2',outboundQuantity);
        scene.quantityEditing=true; scene.quantityDraft=quantityInput.draft();
    } else if (capture) {
        invoke(5);
        for(int t=0;t<45;++t) simulation.tick();
        publish(); paused = true;
    }
    while (window.isOpen()) {
        // 오래 걸린 경로 계산 직후 시간이 한꺼번에 진행되지 않도록 프레임 시간을 제한한다.
        float dt = std::min(clock.restart().asSeconds(), .1f);
        // 완료 여부만 즉시 확인한다. 계산 중에도 창 이동·버튼·그리기는 60fps로 계속된다.
        if(work.valid() && work.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
            work.get(); publish(); syncHistory();
            if(running && !simulation.running()) {
                finishBatch();
            }
        }
        sf::Event event{};
        while (window.pollEvent(event)) {
            if (event.type == sf::Event::Closed) window.close();
            if (event.type == sf::Event::KeyPressed && event.key.code == sf::Keyboard::Space) invoke(7);
            if(event.type==sf::Event::TextEntered && quantityInput.active() && !running) {
                quantityInput.handleUnicode(event.text.unicode,outboundQuantity);
                scene.quantityEditing=quantityInput.active(); scene.quantityDraft=quantityInput.draft();
            }
            if(event.type==sf::Event::KeyPressed && event.key.code==sf::Keyboard::Escape && quantityInput.active()) {
                quantityInput.cancel(); scene.quantityEditing=false; scene.quantityDraft.clear();
            }
            if (event.type == sf::Event::MouseButtonPressed && event.mouseButton.button == sf::Mouse::Left) {
                sf::Vector2f mouse(float(event.mouseButton.x), float(event.mouseButton.y));
                const bool quantityBox=sf::FloatRect(995,178,194,40).contains(mouse);
                if(quantityBox && !running) quantityInput.begin();
                else if(quantityInput.active()) quantityInput.commit(outboundQuantity);
                scene.quantityEditing=quantityInput.active(); scene.quantityDraft=quantityInput.draft();
                for(int tab=0;tab<3;++tab)
                    if(sf::FloatRect(356.f+tab*122.f,26,114,34).contains(mouse)) { viewMode=tab; historyPage=0; }
                if(viewMode!=0 && sf::FloatRect(45,690,95,34).contains(mouse) && historyPage>0) --historyPage;
                if(viewMode!=0 && sf::FloatRect(150,690,95,34).contains(mouse)) ++historyPage;
                for (const auto& button : buttons) if (button.box.contains(mouse)) invoke(button.id);
                for(int choice=0;choice<=4;++choice)
                    if(sf::FloatRect(1002.f+choice*49.f,426,44,28).contains(mouse)) scene.selectedRobot=choice;
                for(int product=0;product<int(inboundProducts().size());++product)
                    if(!running && sf::FloatRect(934.f+product*63.f,120,57,28).contains(mouse)) selectedProduct=product;
                if(viewMode==0) for (int r = 0; r < 4; ++r) for (int c = 0; c < 5; ++c)
                    if (sf::FloatRect(ox + (3 + c * 7) * cell, oy + (2 + r * 5) * cell, 5 * cell, 3 * cell).contains(mouse))
                        selected.shelf = std::string{char('A' + c), char('1' + r)};
            }
        }
        // 현재 키 상태를 매 프레임 읽어 OS 키 반복 지연 없이 작업자를 연속 이동시킨다.
        Position heldDirection{};
        if(sf::Keyboard::isKeyPressed(sf::Keyboard::Left) || sf::Keyboard::isKeyPressed(sf::Keyboard::A)) heldDirection={-1,0};
        else if(sf::Keyboard::isKeyPressed(sf::Keyboard::Right) || sf::Keyboard::isKeyPressed(sf::Keyboard::D)) heldDirection={1,0};
        else if(sf::Keyboard::isKeyPressed(sf::Keyboard::Up) || sf::Keyboard::isKeyPressed(sf::Keyboard::W)) heldDirection={0,-1};
        else if(sf::Keyboard::isKeyPressed(sf::Keyboard::Down) || sf::Keyboard::isKeyPressed(sf::Keyboard::S)) heldDirection={0,1};
        if(personInput.update(heldDirection,dt,paused) && inputs.size()<4) inputs.push_back({0,heldDirection});
        // 입력은 틱 경계에서 순서대로 적용한다. 작업 계산과 사람 이동이 동시에 상태를 쓰지 않는다.
        if(!work.valid() && !inputs.empty()) {
            while(!inputs.empty()) {
                Input input=inputs.front(); inputs.pop_front();
                if(input.button) invoke(input.button);
                else if(!paused && !simulation.movePerson(input.direction)) message="이 위치는 막혀 있습니다. 다른 통로로 이동하세요.";
            }
            publish();
        }
        // 한 번에 하나의 틱만 맡기고 밀린 시간을 누적하지 않아 느린 계획 뒤 급가속을 막는다.
        if (!paused) {
            elapsed=std::min(elapsed+dt*speeds[speedIndex],.12f);
            if(elapsed>=.12f && !work.valid()) {
                elapsed=0;
                work=std::async(std::launch::async,[&simulation] { simulation.tick(); });
            }
        }
        view.draw(canvas,scene,selected,selectedProduct,outboundQuantity,scheduledJobs,running,paused,
                  speeds[speedIndex],speedLabels[speedIndex],message,dt,viewMode,historyPage,history,capture);
        canvas.display();
        window.clear();
        window.draw(sf::Sprite(canvas.getTexture()));
        window.display();
        if(capture) {
            canvas.getTexture().copyToImage().saveToFile("preview.png"); window.close();
        }
    }
    return 0;
} catch(const std::exception& e) {
    // 그래픽 초기화/자동 UI 검증 실패도 파일과 종료 코드로 확인할 수 있게 한다.
    std::ofstream("gui-error.txt") << e.what();
    return 1;
}

