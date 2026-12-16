#pragma once
#include "engine.hpp"

// 키를 처음 누르면 바로 한 칸 이동하고, 계속 누르면 일정한 간격으로 반복 입력한다.
// 운영체제의 키 반복 설정과 무관하게 작업자를 부드럽게 조작하기 위한 상태 객체다.
class PersonInputRepeater {
public:
    bool update(Position heldDirection, float deltaSeconds, bool paused) {
        if (paused || distance({0, 0}, heldDirection) != 1) {
            elapsed_ = 0.f;
            lastDirection_ = {};
            return false;
        }

        if (heldDirection != lastDirection_) elapsed_ = repeatInterval;
        else elapsed_ += deltaSeconds;
        lastDirection_ = heldDirection;

        if (elapsed_ < repeatInterval) return false;
        elapsed_ = 0.f;
        return true;
    }

    static constexpr float repeatInterval = 0.07f;

private:
    float elapsed_ = 0.f;
    Position lastDirection_{};
};

inline void personControlSelfTest() {
    PersonInputRepeater input;
    require(input.update({1, 0}, 0.f, false), "person first held input was delayed");
    require(!input.update({1, 0}, .03f, false), "person input repeated too early");
    require(input.update({1, 0}, .04f, false), "person held input did not repeat");
    require(input.update({0, -1}, 0.f, false), "person direction change was delayed");
    require(!input.update({0, -1}, 1.f, true), "person moved while paused");
    require(input.update({0, -1}, 0.f, false), "person input did not reset after pause");
    require(!input.update({}, 1.f, false), "empty person direction moved");
}
