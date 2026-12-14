// ble_output.cpp —— 蓝牙 HID 输出实现
//
// 报告描述符是整个项目里最需要小心的一块：
// 描述符声明了「这个设备是什么、每个报告有多少字节、每个字节什么含义」，
// 手机完全照着描述符来解析报告。描述符和 touch_report.cpp 里的序列化必须字节级对应。

#include "ble_output.hpp"

#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gatts_api.h"
#include "esp_hid_gap.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "esp_log.h"

static const char* TAG = "ble_output";

// —— 报告描述符 ——
//
// 布局概览：
//   第一个 Application Collection：触摸屏，Report ID 1
//     1 字节  接触计数（当前有几个手指按着）
//     5 个触点，每个 5 字节：
//       1 字节  bit0 = 指尖是否接触屏幕，bit1~bit7 = 触点编号
//       2 字节  X 坐标，小端序，范围 0~10239
//       2 字节  Y 坐标，小端序，范围 0~10239
//     合计 1 + 5 × 5 = 26 字节
//
//   第二个 Application Collection：鼠标，Report ID 2
//     1 字节  按键位图（bit0 左键，bit1 右键，bit2 中键）
//     3 字节  X 位移、Y 位移、滚轮，各为 -127~127 的相对值
//     合计 4 字节

// 单个触点的描述符块，重复 5 次
#define FINGER_BLOCK                                                        \
    0x05, 0x0D,        /*   Usage Page (Digitizers)                     */  \
    0x09, 0x22,        /*   Usage (Finger)                              */  \
    0xA1, 0x02,        /*   Collection (Logical)                        */  \
    0x09, 0x42,        /*     Usage (Tip Switch)                        */  \
    0x15, 0x00,        /*     Logical Minimum (0)                       */  \
    0x25, 0x01,        /*     Logical Maximum (1)                       */  \
    0x75, 0x01,        /*     Report Size (1 bit)                       */  \
    0x95, 0x01,        /*     Report Count (1)                          */  \
    0x81, 0x02,        /*     Input (Data,Var,Abs)                      */  \
    0x09, 0x51,        /*     Usage (Contact Identifier)                */  \
    0x15, 0x00,        /*     Logical Minimum (0)                       */  \
    0x25, 0x7F,        /*     Logical Maximum (127)                     */  \
    0x75, 0x07,        /*     Report Size (7 bits)                      */  \
    0x95, 0x01,        /*     Report Count (1)                          */  \
    0x81, 0x02,        /*     Input (Data,Var,Abs)                      */  \
    0x05, 0x01,        /*     Usage Page (Generic Desktop)              */  \
    0x09, 0x30,        /*     Usage (X)                                 */  \
    0x09, 0x31,        /*     Usage (Y)                                 */  \
    0x15, 0x00,        /*     Logical Minimum (0)                       */  \
    0x26, 0xFF, 0x27,  /*     Logical Maximum (10239)                   */  \
    0x75, 0x10,        /*     Report Size (16 bits)                     */  \
    0x95, 0x02,        /*     Report Count (2)                          */  \
    0x81, 0x02,        /*     Input (Data,Var,Abs)                      */  \
    0xC0,              /*   End Collection                             */

static const uint8_t kReportMap[] = {
    // —— 触摸屏，Report ID 1 ——
    0x05, 0x0D,        // Usage Page (Digitizers)
    0x09, 0x04,        // Usage (Touch Screen)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x01,        //   Report ID (1)

    // 接触计数：当前有几个手指按在屏幕上
    0x05, 0x0D,        //   Usage Page (Digitizers)
    0x09, 0x54,        //   Usage (Contact Count)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x0A,        //   Logical Maximum (10)
    0x75, 0x08,        //   Report Size (8 bits)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x02,        //   Input (Data,Var,Abs)

    // 5 个触点
    FINGER_BLOCK
    FINGER_BLOCK
    FINGER_BLOCK
    FINGER_BLOCK
    FINGER_BLOCK

    0xC0,              // End Collection

    // —— 鼠标，Report ID 2 ——
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x02,        //   Report ID (2)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x03,        //     Usage Maximum (Button 3)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x03,        //     Report Count (3)
    0x75, 0x01,        //     Report Size (1 bit)
    0x81, 0x02,        //     Input (Data,Var,Abs)
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x05,        //     Report Size (5 bits)
    0x81, 0x03,        //     Input (Const,Var,Abs)  —— 补齐到整字节
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8 bits)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data,Var,Rel)
    0xC0,              //   End Collection
    0xC0,              // End Collection
};

// 把描述符交给 esp_hid 组件
static esp_hid_raw_report_map_t s_report_maps[] = {
    {
        .data = kReportMap,
        .len = sizeof(kReportMap),
    },
};

// HID 设备配置。vendor_id/product_id 用的是 Espressif 示例里的测试值，
// 没有申请正式的 USB-IF 厂商 ID，正式产品应当换成自己的。
static esp_hid_device_config_t s_hid_config = {
    .vendor_id = 0x16C0,
    .product_id = 0x05DF,
    .version = 0x0100,
    .device_name = "HID Bridge",
    .manufacturer_name = "hid-bridge",
    .serial_number = "000001",
    .report_maps = s_report_maps,
    .report_maps_len = 1,
};

// 蓝牙 HID 事件回调
void BleOutput::event_handler(void* arg, esp_event_base_t base, int32_t id, void* event_data) {
    BleOutput* self = static_cast<BleOutput*>(arg);
    esp_hidd_event_data_t* param = static_cast<esp_hidd_event_data_t*>(event_data);

    switch (id) {
    case ESP_HIDD_START_EVENT:
        // 协议栈就绪，开始广播，让手机能搜到
        ESP_LOGI(TAG, "蓝牙 HID 已启动，开始广播");
        esp_hid_ble_gap_adv_start();
        break;

    case ESP_HIDD_CONNECT_EVENT:
        ESP_LOGI(TAG, "手机已连接");
        self->connected_ = true;
        break;

    case ESP_HIDD_DISCONNECT_EVENT:
        ESP_LOGI(TAG, "手机已断开，重新开始广播");
        self->connected_ = false;
        esp_hid_ble_gap_adv_start();
        break;

    case ESP_HIDD_PROTOCOL_MODE_EVENT:
        ESP_LOGI(TAG, "协议模式：%s", param->protocol_mode.protocol_mode ? "REPORT" : "BOOT");
        break;

    default:
        break;
    }
}

// 初始化蓝牙并注册 HID 服务
esp_err_t BleOutput::init(const char* device_name) {
    if (device_name != nullptr) {
        s_hid_config.device_name = device_name;
    }

    // 初始化蓝牙协议栈和 GAP（广播、扫描相关）
    esp_err_t err = esp_hid_gap_init(HIDD_BLE_MODE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "蓝牙 GAP 初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    // 把本地 ATT MTU 提到最大。触摸报告有 26 字节，
    // 默认的 23 字节 MTU 装不下（扣除协议头只剩 20 字节可用）。
    err = esp_ble_gatt_set_local_mtu(517);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "设置本地 MTU 失败: %s，触摸报告可能发不出去", esp_err_to_name(err));
    }

    // 设置广播参数：外观用「通用 HID」，名字用设备名
    err = esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_GENERIC, s_hid_config.device_name);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "广播参数初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    // 把 esp_hid 组件内部的 GATTS 事件处理函数注册到协议栈
    err = esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "注册 GATTS 回调失败: %s", esp_err_to_name(err));
        return err;
    }

    // 创建 HID 设备，传输方式选 BLE
    err = esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE, &BleOutput::event_handler, &dev_);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HID 设备初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    // 上报电池电量（有些手机会因为没有电量服务而不显示设备）
    esp_hidd_dev_battery_set(dev_, 100);

    ESP_LOGI(TAG, "蓝牙 HID 输出就绪，设备名：%s", s_hid_config.device_name);
    return ESP_OK;
}

// 发送一帧多点触摸报告
esp_err_t BleOutput::send_digitizer(const TouchPoint* fingers) {
    if (dev_ == nullptr || !connected_) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[kDigitizerReportLen];
    build_digitizer_report(fingers, buf);
    // 参数依次是：设备句柄、报告映射表序号、报告 ID、数据、数据长度
    return esp_hidd_dev_input_set(dev_, 0, kReportIdDigitizer, buf, sizeof(buf));
}

// 发送一帧鼠标报告
esp_err_t BleOutput::send_mouse(const MouseFrame& frame) {
    if (dev_ == nullptr || !connected_) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[kMouseReportLen];
    buf[0] = frame.buttons;
    buf[1] = static_cast<uint8_t>(frame.dx);
    buf[2] = static_cast<uint8_t>(frame.dy);
    buf[3] = static_cast<uint8_t>(frame.wheel);
    return esp_hidd_dev_input_set(dev_, 0, kReportIdMouse, buf, sizeof(buf));
}
