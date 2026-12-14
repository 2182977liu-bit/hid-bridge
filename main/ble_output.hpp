// ble_output.hpp —— 蓝牙 HID 输出：把触点状态发给手机
//
// 手机把板子识别成一个蓝牙 HID 设备。板子对外声明两种能力：
//   Report ID 1：多点触摸屏（digitizer），首选
//   Report ID 2：鼠标，保底
// 两种能力同时声明，由固件决定实际发送哪一种，方便在触摸不被识别时立刻退到鼠标模式。

#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_hid_common.h"
#include "esp_hidd.h"
#include "mapper.hpp"
#include "touch_report.hpp"

// 报告 ID，必须和 ble_output.cpp 里报告描述符中的 Report ID 一致
constexpr size_t kReportIdDigitizer = 1;
constexpr size_t kReportIdMouse = 2;

class BleOutput {
public:
    // 初始化蓝牙协议栈、注册 HID 服务并开始广播。
    // device_name 是手机蓝牙列表里看到的名字。
    esp_err_t init(const char* device_name);

    // 手机是否已连接。报告只有在连接状态下才能发送。
    bool connected() const { return connected_; }

    // 发送一帧多点触摸报告
    esp_err_t send_digitizer(const TouchPoint* fingers);

    // 发送一帧鼠标报告（保底模式）
    esp_err_t send_mouse(const MouseFrame& frame);

private:
    // 蓝牙 HID 事件回调（连接、断开、开始广播等）
    static void event_handler(void* arg, esp_event_base_t base, int32_t id, void* event_data);

    esp_hidd_dev_t* dev_ = nullptr;  // HID 设备句柄
    bool connected_ = false;         // 手机是否已连接
};
