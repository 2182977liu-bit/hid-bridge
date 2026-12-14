// touch_report.cpp —— 触点状态到 HID 报告的序列化
// 纯 C++，不碰硬件，可在电脑上直接编译做单元测试。

#include "touch_report.hpp"

namespace {

// 鼠标保底模式的换算比例：归一化坐标每变化 1000 单位（约为屏幕宽度的十分之一），
// 对应鼠标 127 个计数。这样一帧最多能表达整个行程，不会溢出。
constexpr int32_t kMouseScaleNum = 127;
constexpr int32_t kMouseScaleDen = 1000;

// 把相对位移夹到 int8_t 能表示的范围。
inline int8_t clamp_delta(int32_t v) {
    if (v < -127) return -127;
    if (v > 127) return 127;
    return static_cast<int8_t>(v);
}

}  // namespace

// 把触点状态写成 digitizer 报告。
void build_digitizer_report(const TouchPoint* fingers, uint8_t* out) {
    uint8_t contact_count = 0;

    for (size_t i = 0; i < kMaxFingers; ++i) {
        const TouchPoint& f = fingers[i];
        // 每个触点占 5 字节，从 out[1] 开始依次排列
        uint8_t* p = out + 1 + i * 5;

        if (f.down) {
            ++contact_count;
        }
        // 状态字节：bit0 是「指尖是否接触屏幕」，bit1~bit7 是触点编号。
        // 编号必须和描述符里 Contact Identifier 的含义一致，这里直接用槽位序号。
        p[0] = static_cast<uint8_t>((f.down ? 0x01 : 0x00) | (static_cast<uint8_t>(i) << 1));
        // X、Y 各占 2 字节，小端序（低字节在前）
        p[1] = static_cast<uint8_t>(f.x & 0xFF);
        p[2] = static_cast<uint8_t>((f.x >> 8) & 0xFF);
        p[3] = static_cast<uint8_t>(f.y & 0xFF);
        p[4] = static_cast<uint8_t>((f.y >> 8) & 0xFF);
    }

    // 第 0 字节是当前接触计数
    out[0] = contact_count;
}

// 根据前后两帧触点状态，算出一帧鼠标报告（保底模式）。
MouseFrame build_mouse_frame(const TouchPoint* prev, const TouchPoint* cur) {
    MouseFrame frame = {0, 0, 0, 0};

    // 找到第一个处于按下状态的触点，把它当作鼠标指针
    int idx = -1;
    for (size_t i = 0; i < kMaxFingers; ++i) {
        if (cur[i].down) {
            idx = static_cast<int>(i);
            break;
        }
    }
    if (idx < 0) {
        // 没有任何触点按下：按键全松，位移为 0
        return frame;
    }

    // 有触点按下就认为鼠标左键按下
    frame.buttons = kMouseLeft;

    // 指针位置的变化量换算成鼠标相对位移
    const int32_t dx = (static_cast<int32_t>(cur[idx].x) - static_cast<int32_t>(prev[idx].x)) *
                       kMouseScaleNum / kMouseScaleDen;
    const int32_t dy = (static_cast<int32_t>(cur[idx].y) - static_cast<int32_t>(prev[idx].y)) *
                       kMouseScaleNum / kMouseScaleDen;
    frame.dx = clamp_delta(dx);
    frame.dy = clamp_delta(dy);
    return frame;
}
