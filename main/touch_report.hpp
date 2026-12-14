// touch_report.hpp —— 把触点状态序列化成 HID 输入报告
// 平台无关，不依赖 ESP-IDF，可在电脑上直接编译做单元测试。
//
// 两种输出形态：
//   1. digitizer（多点触摸屏）：首选。手机把板子当成外接触摸屏，触点直接对应屏幕坐标。
//   2. mouse（鼠标）：保底。手机把板子当成蓝牙鼠标，靠指针移动和左键点击间接操作。
//      精度差、多点做不到，但几乎所有 Android 机型都认，用来验证整条链路是否连通。

#pragma once

#include "keymap.hpp"
#include "mapper.hpp"  // TouchPoint

// digitizer 报告长度：1 字节接触计数 + 每个触点 5 字节（状态 1 + X 2 + Y 2）。
// 5 个触点时为 26 字节。
constexpr size_t kDigitizerReportLen = 1 + kMaxFingers * 5;

// 鼠标报告长度：按键 1 + X 位移 1 + Y 位移 1 + 滚轮 1。
constexpr size_t kMouseReportLen = 4;

// 把触点状态写成 digitizer 报告。
// out 必须至少有 kDigitizerReportLen 字节。
//
// 报告布局（与 ble_output.cpp 里的报告描述符一一对应，改一处必须改另一处）：
//   out[0]            接触计数：当前处于按下状态的触点数量
//   out[1 + 5*i]      触点 i 的状态字节：bit0 = 是否按下，bit1~bit7 = 触点编号 i
//   out[2 + 5*i]~[3]  触点 i 的 X 坐标，小端序，范围 0~kCoordMax
//   out[4 + 5*i]~[5]  触点 i 的 Y 坐标，小端序，范围 0~kCoordMax
void build_digitizer_report(const TouchPoint* fingers, uint8_t* out);

// 鼠标保底模式用的一帧数据。
struct MouseFrame {
    uint8_t buttons;  // 按键位图：有触点按下时置左键
    int8_t dx;        // 水平相对位移
    int8_t dy;        // 垂直相对位移
    int8_t wheel;     // 滚轮（保底模式暂不使用）
};

// 根据前后两帧触点状态，算出一帧鼠标报告。
// 规则：取第一个处于按下状态的触点当作「指针」，它移动了多少就输出多少相对位移；
// 只要有触点按下就认为鼠标左键按下。精度有限，仅用于验证链路。
MouseFrame build_mouse_frame(const TouchPoint* prev, const TouchPoint* cur);
