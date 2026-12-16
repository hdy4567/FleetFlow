#pragma once
#include "engine.hpp"
#include <cstdint>

// 가운데 수량 칸을 클릭한 뒤 숫자를 직접 입력하는 작은 편집 상태다.
class QuantityInput {
public:
    static constexpr int maximum=100;

    void begin() { active_=true; draft_.clear(); }
    void cancel() { active_=false; draft_.clear(); }
    bool active() const { return active_; }
    const std::string& draft() const { return draft_; }

    void commit(int& quantity) {
        if(!draft_.empty()) quantity=std::clamp(std::stoi(draft_),1,maximum);
        active_=false; draft_.clear();
    }

    void handleUnicode(std::uint32_t code,int& quantity) {
        if(!active_) return;
        if(code==8) {
            if(!draft_.empty()) draft_.pop_back();
        } else if(code==13 || code==10) {
            commit(quantity);
        } else if(code>='0' && code<='9' && draft_.size()<3) {
            draft_.push_back(static_cast<char>(code));
        }
    }

private:
    bool active_=false;
    std::string draft_;
};

inline void quantityInputSelfTest() {
    QuantityInput input; int quantity=1;
    input.begin(); input.handleUnicode('1',quantity); input.handleUnicode('2',quantity); input.handleUnicode(13,quantity);
    require(quantity==12 && !input.active(),"typed quantity was not committed");
    input.begin(); input.handleUnicode('9',quantity); input.handleUnicode('9',quantity); input.handleUnicode('9',quantity); input.commit(quantity);
    require(quantity==QuantityInput::maximum,"typed quantity maximum was not enforced");
    input.begin(); input.handleUnicode('4',quantity); input.handleUnicode(8,quantity); input.commit(quantity);
    require(quantity==QuantityInput::maximum,"empty quantity unexpectedly changed the value");
}
