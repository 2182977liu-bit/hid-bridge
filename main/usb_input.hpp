// usb_input.hpp —— USB Host 输入：读取插在板子上的键盘和鼠标
//
// 键盘和鼠标通过 USB 接到 ESP32-S3 的 USB 口（有线，或 2.4G 接收器）。
// 板子作为 USB Host 读取它们的 HID 报文，翻译成 KeyEvent / MouseEvent，
// 放进队列交给主循环处理。
//
// 为什么要用队列：HID 报文回调运行在 USB Host 驱动的任务里，
// 而蓝牙发送会阻塞，不能在驱动回调里直接发。把事件放进队列，
// 由主循环统一处理映射和发送，逻辑集中、线程安全。

#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "keymap.hpp"
#include "mapper.hpp"
#include "usb/hid_host.h"

// 放进队列的事件
struct InputEvent {
    enum class Type : uint8_t {
        Key,           // 键盘按键按下或抬起
        Mouse,         // 鼠标移动或按键变化
        Disconnected,  // 设备被拔出
    } type;
    KeyEvent key;      // type == Key 时有效
    MouseEvent mouse;  // type == Mouse 时有效
};

class UsbInput {
public:
    // 安装 USB Host 库和 HID 驱动，创建事件队列
    esp_err_t init();

    // 事件队列，主循环从这里取事件
    QueueHandle_t queue() const { return queue_; }

private:
    // USB Host 库自己的事件处理任务（处理枚举、断开等底层事件）
    static void usb_lib_task(void* arg);
    // HID 驱动回调：有设备接入
    static void device_event_cb(hid_host_device_handle_t handle,
                                const hid_host_driver_event_t event, void* arg);
    // HID 驱动回调：设备发来输入报告，或设备断开
    static void interface_event_cb(hid_host_device_handle_t handle,
                                   const hid_host_interface_event_t event, void* arg);

    // 把一帧 HID 报文翻译成事件
    void handle_keyboard_report(const uint8_t* data, size_t len);
    void handle_mouse_report(const uint8_t* data, size_t len);
    // 把事件放进队列（队列满时丢弃，保证不阻塞驱动回调）
    void push_event(const InputEvent& ev);

    QueueHandle_t queue_ = nullptr;

    // 键盘上一帧报文。键盘报文是「当前有哪些键按着」的状态快照，
    // 必须和上一帧对比才能得出按下/抬起事件。
    uint8_t prev_kbd_[8] = {0};
    bool prev_kbd_valid_ = false;

    static UsbInput* s_instance;  // 静态回调需要通过它找到对象
};
