// keymap.hpp —— 映射表的数据结构定义
// 这个文件不依赖 ESP-IDF，可以直接在电脑上编译做单元测试。
//
// 设计要点：
//   1. 坐标一律用「归一化值」0~kCoordMax，不存像素。HID 触摸屏上报的是绝对坐标，
//      手机会按屏幕物理尺寸再换算一次，存归一化值才能换手机不用改配置。
//   2. 每个绑定独占一个触点编号（finger）。同一个手指编号不能被两个绑定占用，
//      否则两个按键会互相踩，运行时会出现「松开一个键另一个键也断了」的怪现象。
//   3. kCoordMax 必须和 touch_report.cpp 里 HID 报告描述符的 Logical Maximum 完全一致，
//      改一处就要改另一处。

#pragma once

#include <stddef.h>
#include <stdint.h>

// 归一化坐标上限。对应报告描述符里 X/Y 的 Logical Maximum（0x27FF = 10239）。
constexpr uint16_t kCoordMax = 10239;

// 同时支持的最大触点数。每个触点在 HID 报告里占 5 字节，
// 8 个触点 + 1 字节接触计数 = 41 字节，BLE 把 MTU 协商上去之后单个报文能装下。
constexpr size_t kMaxFingers = 8;

// 映射表最多容纳的绑定条数。64 条 × 12 字节 ≈ 768 字节，放 NVS 分区绰绰有余。
constexpr size_t kMaxBindings = 64;

// 绑定来源：这个绑定是键盘上的键，还是鼠标上的按键。
enum class Source : uint8_t {
    Keyboard = 0,     // code 字段是键盘 HID Usage ID
    MouseButton = 1,  // code 字段是鼠标按键位图（bit0=左键，bit1=右键，bit2=中键）
};

// 动作类型：键按下时触点怎么动。
enum class Action : uint8_t {
    Hold = 0,    // 按住型：键按下→触点按下，键松开→触点抬起（走位、开镜这类）
    Tap = 1,     // 点按型：键按下后触点按下 tap_ms 毫秒再自动抬起（单击、确认这类）
    Toggle = 2,  // 开关型：每按一次键，触点状态翻转一次（需要持续按住的开关类按钮）
};

// 一条绑定：把一个物理输入映射到屏幕上的一个点。
struct Binding {
    Source source;      // 来源：键盘还是鼠标按键
    uint8_t code;       // 键盘 Usage ID，或鼠标按键位图
    uint8_t modifiers;  // 键盘修饰键位图要求；0 表示不检查修饰键
    Action action;      // 动作类型
    uint8_t finger;     // 占用的触点编号，0 ~ kMaxFingers-1
    uint16_t x;         // 目标点横坐标（归一化）
    uint16_t y;         // 目标点纵坐标（归一化）
    uint16_t tap_ms;    // Tap 型的按下持续时间（毫秒），其他类型填 0
    uint8_t used;       // 该条目是否有效：1=有效，0=空槽
};

// 鼠标视角参数：鼠标移动会驱动一个「视角触点」在屏幕上拖动。
struct ViewConfig {
    uint8_t finger;      // 视角触点占用的触点编号
    uint16_t anchor_x;   // 视角触点的起始横坐标（归一化）
    uint16_t anchor_y;   // 视角触点的起始纵坐标（归一化）
    uint16_t sens;       // 灵敏度：鼠标每移动 1 个计数，触点移动多少归一化单位
    uint8_t enabled;     // 是否启用鼠标视角：1=启用，0=关闭
};

// 默认视角参数：触点 0，屏幕右侧中部，灵敏度 8。
constexpr ViewConfig kDefaultView = {
    .finger = 0,
    .anchor_x = 7500,
    .anchor_y = 5000,
    .sens = 8,
    .enabled = 1,
};

// 键盘修饰键位图（HID 报文第 0 字节）。
constexpr uint8_t kModLeftCtrl = 0x01;
constexpr uint8_t kModLeftShift = 0x02;
constexpr uint8_t kModLeftAlt = 0x04;
constexpr uint8_t kModLeftGui = 0x08;
constexpr uint8_t kModRightCtrl = 0x10;
constexpr uint8_t kModRightShift = 0x20;
constexpr uint8_t kModRightAlt = 0x40;
constexpr uint8_t kModRightGui = 0x80;

// 鼠标按键位图（HID 鼠标报文第 0 字节）。
constexpr uint8_t kMouseLeft = 0x01;
constexpr uint8_t kMouseRight = 0x02;
constexpr uint8_t kMouseMiddle = 0x04;
