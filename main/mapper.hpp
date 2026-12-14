// mapper.hpp —— 映射层：把键盘/鼠标事件翻译成屏幕触点状态
// 平台无关，不依赖 ESP-IDF，可在电脑上直接编译做单元测试。
//
// 核心规则只有一句：键按下 → 占用一个触点并按下；键松开 → 释放这个触点。
// 每个绑定有自己固定的触点编号，所以多个键同时按下就是多个触点同时按下，
// 松开其中一个不影响其他触点——这是「边走位边开火」能成立的基础。

#pragma once

#include "keymap.hpp"

// 键盘事件：由 USB Host 逐帧对比上一帧报文后得出（键盘报文是状态快照，不是事件流）。
struct KeyEvent {
    uint8_t code;       // 发生变化的键码（HID Usage ID）
    bool pressed;       // true=按下，false=抬起
    uint8_t modifiers;  // 当前帧的修饰键位图
};

// 鼠标事件：一次鼠标报文带来的变化。
struct MouseEvent {
    uint8_t buttons;    // 当前按下的鼠标按键位图
    int16_t dx;         // 本次水平位移（计数）
    int16_t dy;         // 本次垂直位移（计数）
    int16_t wheel;      // 本次滚轮变化
};

// 一个触点当前的状态。
struct TouchPoint {
    bool down;      // 是否按下
    uint16_t x;     // 当前位置（归一化）
    uint16_t y;     // 当前位置（归一化）
};

class Mapper {
public:
    Mapper();

    // 载入映射表。返回 false 表示表里有冲突（同一触点被多个绑定占用）或数据非法，
    // 此时旧的映射表保持不变，调用方应当拒绝这次配置并记录日志。
    bool set_bindings(const Binding* list, size_t count);

    // 载入鼠标视角参数。finger 越界或与已有绑定冲突时返回 false。
    bool set_view(const ViewConfig& view);

    // 处理一个键盘事件。返回 true 表示触点状态发生了变化，需要发送新报告。
    bool on_key(const KeyEvent& ev);

    // 处理一个鼠标事件。返回 true 表示触点状态发生了变化。
    bool on_mouse(const MouseEvent& ev);

    // 推进定时器：给刚触发的 Tap 设定截止时间，并把到期的 Tap 型触点释放掉。
    // now_ms 是单调递增的毫秒时间戳。返回 true 表示有触点被释放，需要发送新报告。
    bool tick(uint32_t now_ms);

    // 读取当前全部触点状态（固定 kMaxFingers 个槽位）。
    const TouchPoint* fingers() const { return fingers_; }

    // 读取当前映射表和视角参数（配置页要显示它们）。
    const Binding* bindings() const { return bindings_; }
    size_t binding_count() const { return binding_count_; }
    const ViewConfig& view() const { return view_; }

    // 是否有状态变化尚未发送。发送后调用 clear_dirty()。
    bool dirty() const { return dirty_; }
    void clear_dirty() { dirty_ = false; }

    // 全部触点抬起（蓝牙断开或 USB 设备拔出时调用，避免手机上残留按住的触点）。
    void release_all();

private:
    // 找到能匹配某个键盘键码的绑定。modifiers 为 0 的绑定不检查修饰键。
    const Binding* find_key_binding(uint8_t code, uint8_t modifiers) const;
    // 找到能匹配某个鼠标按键的绑定。
    const Binding* find_mouse_binding(uint8_t button_bit) const;
    // 触发一次 Tap：触点按下并登记时长，具体截止时间由 tick() 根据当前时间设定。
    void arm_tap(uint8_t finger, uint16_t ms);

    Binding bindings_[kMaxBindings];       // 映射表
    size_t binding_count_;                 // 有效绑定条数
    ViewConfig view_;                      // 鼠标视角参数
    TouchPoint fingers_[kMaxFingers];      // 触点状态

    // Tap 型触点的定时状态。
    // pending：刚按下、还没设定截止时间；armed：已设定截止时间、等待到期。
    bool tap_pending_[kMaxFingers];
    uint16_t tap_ms_[kMaxFingers];         // 待设定的按下时长
    bool tap_armed_[kMaxFingers];
    uint32_t tap_deadline_[kMaxFingers];   // 截止时间戳

    uint8_t prev_buttons_;                 // 上一帧鼠标按键位图，用来算按下/抬起
    bool dirty_;                           // 是否有未发送的变化
};
