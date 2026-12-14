// test_main.cpp —— 映射层与报告序列化的主机端单元测试
// 这些代码不依赖 ESP-IDF，直接用 g++ 编译就能跑：
//   g++ -std=c++17 -I../main ../main/mapper.cpp ../main/touch_report.cpp test_main.cpp -o test_main && ./test_main
//
// 之所以把映射层抽成平台无关的代码，就是为了让这部分逻辑能在没有硬件的电脑上验证。

#include <stdio.h>
#include <string.h>

#include "keymap.hpp"
#include "mapper.hpp"
#include "touch_report.hpp"

// —— 极简测试框架 ——
static int g_failed = 0;
static int g_passed = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (cond) {                                                             \
            ++g_passed;                                                         \
        } else {                                                                \
            ++g_failed;                                                         \
            printf("  [失败] %s:%d  条件不成立: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                       \
    } while (0)

// 构造一条键盘绑定的辅助函数，省得每个用例都写一大段
static Binding key_binding(uint8_t code, uint8_t finger, uint16_t x, uint16_t y,
                           Action action = Action::Hold, uint16_t tap_ms = 0) {
    Binding b;
    memset(&b, 0, sizeof(b));
    b.source = Source::Keyboard;
    b.code = code;
    b.modifiers = 0;
    b.action = action;
    b.finger = finger;
    b.x = x;
    b.y = y;
    b.tap_ms = tap_ms;
    b.used = 1;
    return b;
}

// 构造一条鼠标按键绑定
static Binding mouse_binding(uint8_t button_bit, uint8_t finger, uint16_t x, uint16_t y,
                             Action action = Action::Hold) {
    Binding b = key_binding(0, finger, x, y, action);
    b.source = Source::MouseButton;
    b.code = button_bit;
    return b;
}

// 用例 1：按住型按键——按下触点落下，松开触点抬起，坐标正确
static void test_hold() {
    printf("用例 1：按住型按键\n");
    Mapper m;
    // 关闭鼠标视角，避免和按键触点抢编号
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    CHECK(m.set_view(view));

    Binding list[1] = {key_binding(0x1A /* W */, 1, 2000, 8000)};
    CHECK(m.set_bindings(list, 1));

    // 按下 W：触点 1 应当按下并落在 (2000, 8000)
    KeyEvent down = {0x1A, true, 0};
    CHECK(m.on_key(down));
    CHECK(m.fingers()[1].down);
    CHECK(m.fingers()[1].x == 2000);
    CHECK(m.fingers()[1].y == 8000);
    CHECK(m.dirty());

    // 松开 W：触点 1 应当抬起
    KeyEvent up = {0x1A, false, 0};
    CHECK(m.on_key(up));
    CHECK(!m.fingers()[1].down);
}

// 用例 2：多个键同时按下，互不干扰
static void test_multi_key() {
    printf("用例 2：多键同时按下\n");
    Mapper m;
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    m.set_view(view);

    Binding list[3] = {
        key_binding(0x1A /* W */, 1, 2000, 8000),
        key_binding(0x04 /* A */, 2, 1000, 9000),
        key_binding(0x2C /* 空格 */, 3, 9000, 9000),
    };
    CHECK(m.set_bindings(list, 3));

    KeyEvent w = {0x1A, true, 0};
    KeyEvent a = {0x04, true, 0};
    KeyEvent space = {0x2C, true, 0};
    m.on_key(w);
    m.on_key(a);
    m.on_key(space);
    // 三个触点应当同时按下
    CHECK(m.fingers()[1].down);
    CHECK(m.fingers()[2].down);
    CHECK(m.fingers()[3].down);

    // 松开 W，另外两个触点必须保持按下
    KeyEvent w_up = {0x1A, false, 0};
    CHECK(m.on_key(w_up));
    CHECK(!m.fingers()[1].down);
    CHECK(m.fingers()[2].down);
    CHECK(m.fingers()[3].down);
}

// 用例 3：点按型按键——按下后到期自动抬起
static void test_tap() {
    printf("用例 3：点按型按键\n");
    Mapper m;
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    m.set_view(view);

    Binding list[1] = {key_binding(0x28 /* 回车 */, 2, 5000, 5000, Action::Tap, 50)};
    CHECK(m.set_bindings(list, 1));

    KeyEvent down = {0x28, true, 0};
    CHECK(m.on_key(down));
    CHECK(m.fingers()[2].down);

    // 第一次 tick 只是设定截止时间，触点仍然按下
    m.tick(1000);
    CHECK(m.fingers()[2].down);
    // 还没到期
    m.tick(1030);
    CHECK(m.fingers()[2].down);
    // 到期（1000 + 50 = 1050），触点应当抬起
    CHECK(m.tick(1050));
    CHECK(!m.fingers()[2].down);
}

// 用例 4：开关型按键——每按一次翻转一次
static void test_toggle() {
    printf("用例 4：开关型按键\n");
    Mapper m;
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    m.set_view(view);

    Binding list[1] = {key_binding(0x1B /* S */, 1, 3000, 3000, Action::Toggle)};
    CHECK(m.set_bindings(list, 1));

    KeyEvent down = {0x1B, true, 0};
    KeyEvent up = {0x1B, false, 0};

    m.on_key(down);
    CHECK(m.fingers()[1].down);
    m.on_key(up);  // 松开不影响状态
    CHECK(m.fingers()[1].down);

    m.on_key(down);  // 再按一次：翻转回抬起
    CHECK(!m.fingers()[1].down);
}

// 用例 5：映射表冲突检测
static void test_conflict() {
    printf("用例 5：映射表冲突检测\n");
    Mapper m;
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    m.set_view(view);

    // 两个绑定占用同一个触点编号：应当被拒绝
    Binding bad[2] = {
        key_binding(0x1A, 1, 100, 100),
        key_binding(0x04, 1, 200, 200),
    };
    CHECK(!m.set_bindings(bad, 2));

    // 触点编号越界：应当被拒绝
    Binding out_of_range[1] = {key_binding(0x1A, kMaxFingers, 100, 100)};
    CHECK(!m.set_bindings(out_of_range, 1));

    // 坐标越界：应当被拒绝
    Binding bad_coord[1] = {key_binding(0x1A, 1, kCoordMax + 1, 100)};
    CHECK(!m.set_bindings(bad_coord, 1));

    // 绑定占用视角触点编号：应当被拒绝（视角默认占用触点 0）
    Mapper m2;
    Binding conflict_view[1] = {key_binding(0x1A, kDefaultView.finger, 100, 100)};
    CHECK(!m2.set_bindings(conflict_view, 1));
}

// 用例 6：鼠标移动驱动视角触点，并正确夹到屏幕边界
static void test_mouse_view() {
    printf("用例 6：鼠标视角拖动\n");
    Mapper m;
    // 默认视角：触点 0，锚点 (7500, 5000)，灵敏度 8
    MouseEvent mv = {0, 10, 0, 0};  // 向右移动 10 个计数
    CHECK(m.on_mouse(mv));
    CHECK(m.fingers()[0].down);
    // 7500 + 10 × 8 = 7580
    CHECK(m.fingers()[0].x == 7580);
    CHECK(m.fingers()[0].y == 5000);

    // 一直往右拖：应当停在右边界，不会越界
    for (int i = 0; i < 200; ++i) {
        MouseEvent big = {0, 100, 0, 0};
        m.on_mouse(big);
    }
    CHECK(m.fingers()[0].x == kCoordMax);

    // 鼠标左键绑定：按下触点 1，松开抬起
    Binding list[1] = {mouse_binding(kMouseLeft, 1, 9500, 9500)};
    CHECK(m.set_bindings(list, 1));

    MouseEvent press = {kMouseLeft, 0, 0, 0};
    CHECK(m.on_mouse(press));
    CHECK(m.fingers()[1].down);

    MouseEvent release = {0, 0, 0, 0};
    CHECK(m.on_mouse(release));
    CHECK(!m.fingers()[1].down);
}

// 用例 7：digitizer 报告的字节布局
static void test_digitizer_report() {
    printf("用例 7：digitizer 报告序列化\n");
    TouchPoint fingers[kMaxFingers];
    memset(fingers, 0, sizeof(fingers));
    // 触点 1 按下在 (0x1234, 0x5678)，触点 3 按下在 (0x0001, 0x0002)
    fingers[1].down = true;
    fingers[1].x = 0x1234;
    fingers[1].y = 0x5678;
    fingers[3].down = true;
    fingers[3].x = 0x0001;
    fingers[3].y = 0x0002;

    uint8_t report[kDigitizerReportLen];
    memset(report, 0xAA, sizeof(report));  // 先填脏数据，确认每个字节都被正确写入
    build_digitizer_report(fingers, report);

    // 接触计数：有 2 个触点按下
    CHECK(report[0] == 2);

    // 触点 1 的 5 个字节：状态 + X 小端 + Y 小端
    const uint8_t* p1 = report + 1 + 1 * 5;
    CHECK(p1[0] == (0x01 | (1 << 1)));  // 按下 + 编号 1
    CHECK(p1[1] == 0x34);               // X 低字节
    CHECK(p1[2] == 0x12);               // X 高字节
    CHECK(p1[3] == 0x78);               // Y 低字节
    CHECK(p1[4] == 0x56);               // Y 高字节

    // 触点 3
    const uint8_t* p3 = report + 1 + 3 * 5;
    CHECK(p3[0] == (0x01 | (3 << 1)));
    CHECK(p3[1] == 0x01);
    CHECK(p3[3] == 0x02);

    // 触点 0 没有按下：状态字节里 tip 位为 0，但编号仍然要写对
    const uint8_t* p0 = report + 1;
    CHECK(p0[0] == (0x00 | (0 << 1)));
}

// 用例 8：鼠标保底模式的换算
static void test_mouse_frame() {
    printf("用例 8：鼠标保底模式换算\n");
    TouchPoint prev[kMaxFingers];
    TouchPoint cur[kMaxFingers];
    memset(prev, 0, sizeof(prev));
    memset(cur, 0, sizeof(cur));

    // 没有任何触点按下：按键全松，位移为 0
    MouseFrame f0 = build_mouse_frame(prev, cur);
    CHECK(f0.buttons == 0);
    CHECK(f0.dx == 0);

    // 触点 0 从 (0, 0) 移到 (1000, 500)：位移 1000 单位 ≈ 127 计数，500 ≈ 63
    cur[0].down = true;
    cur[0].x = 1000;
    cur[0].y = 500;
    MouseFrame f1 = build_mouse_frame(prev, cur);
    CHECK(f1.buttons == kMouseLeft);
    CHECK(f1.dx == 127);
    CHECK(f1.dy == 63);
}

// 用例 9：release_all 之后所有触点抬起
static void test_release_all() {
    printf("用例 9：全部触点释放\n");
    Mapper m;
    ViewConfig view = kDefaultView;
    view.enabled = 0;
    m.set_view(view);

    Binding list[2] = {
        key_binding(0x1A, 1, 100, 100),
        key_binding(0x04, 2, 200, 200),
    };
    m.set_bindings(list, 2);

    KeyEvent w = {0x1A, true, 0};
    KeyEvent a = {0x04, true, 0};
    m.on_key(w);
    m.on_key(a);
    CHECK(m.fingers()[1].down);
    CHECK(m.fingers()[2].down);

    m.release_all();
    for (size_t i = 0; i < kMaxFingers; ++i) {
        CHECK(!m.fingers()[i].down);
    }
}

int main() {
    printf("=== 映射层单元测试 ===\n");
    test_hold();
    test_multi_key();
    test_tap();
    test_toggle();
    test_conflict();
    test_mouse_view();
    test_digitizer_report();
    test_mouse_frame();
    test_release_all();
    printf("=== 通过 %d 项，失败 %d 项 ===\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
