// usb_input.cpp —— USB Host 输入实现

#include "usb_input.hpp"

#include <string.h>

#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "usb/usb_host.h"

static const char* TAG = "usb_input";

UsbInput* UsbInput::s_instance = nullptr;

// 事件队列长度。键盘鼠标报文频率很高（一把 1000Hz 的鼠标每秒 1000 帧），
// 队列太短会丢事件，64 足够吸收主循环的短暂延迟。
constexpr size_t kEventQueueLen = 64;

// 判断 6 个按键槽位里是否包含某个键码
static bool slots_contain(const uint8_t* slots, size_t count, uint8_t code) {
    for (size_t i = 0; i < count; ++i) {
        if (slots[i] == code) {
            return true;
        }
    }
    return false;
}

// USB Host 库的事件处理任务。
// 这个任务只负责把 USB 底层事件（设备接入、枚举、断开）分发出去，
// 实际的 HID 报文由 HID 驱动自己的后台任务回调。
void UsbInput::usb_lib_task(void* arg) {
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_config));
    ESP_LOGI(TAG, "USB Host 库已安装");

    while (true) {
        uint32_t event_flags = 0;
        // 阻塞等待 USB 底层事件
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            // 所有客户端都注销了，释放设备资源后退出
            usb_host_device_free_all();
            break;
        }
    }
    vTaskDelete(nullptr);
}

// HID 驱动回调：有 HID 设备接入
void UsbInput::device_event_cb(hid_host_device_handle_t handle,
                               const hid_host_driver_event_t event, void* arg) {
    if (event != HID_HOST_DRIVER_EVENT_CONNECTED) {
        return;
    }

    // 查询设备类型：是不是 boot 协议的键盘或鼠标
    hid_host_dev_params_t params;
    if (hid_host_device_get_params(handle, &params) != ESP_OK) {
        ESP_LOGE(TAG, "读取设备参数失败");
        return;
    }

    const bool is_boot = (params.sub_class == HID_SUBCLASS_BOOT_INTERFACE);
    const bool is_keyboard = (params.proto == HID_PROTOCOL_KEYBOARD);
    const bool is_mouse = (params.proto == HID_PROTOCOL_MOUSE);

    if (!is_boot || (!is_keyboard && !is_mouse)) {
        ESP_LOGW(TAG, "接入的设备不是 boot 键盘/鼠标（subclass=%d proto=%d），暂不支持",
                 params.sub_class, params.proto);
        // 不打开这个设备，驱动不会给它发传输请求
        return;
    }

    // 注册接口回调，然后打开并启动设备
    const hid_host_device_config_t dev_config = {
        .callback = &UsbInput::interface_event_cb,
        .callback_arg = nullptr,
    };
    if (hid_host_device_open(handle, &dev_config) != ESP_OK) {
        ESP_LOGE(TAG, "打开设备失败");
        return;
    }

    // 把设备切到 boot 协议，报文格式就固定了：
    // 键盘 8 字节（修饰键 + 保留 + 6 个键码），鼠标 3~4 字节（按键 + X + Y + 滚轮）。
    // 这样就不用解析各家不同的报告描述符。
    hid_class_request_set_protocol(handle, HID_REPORT_PROTOCOL_BOOT);
    if (is_keyboard) {
        // 关闭键盘的空闲省电上报（参数是 report_id=0 表示全部、idle_rate=0 表示不省电）
        hid_class_request_set_idle(handle, 0, 0);
    }

    if (hid_host_device_start(handle) != ESP_OK) {
        ESP_LOGE(TAG, "启动设备失败");
        return;
    }

    ESP_LOGI(TAG, "%s 已接入", is_keyboard ? "键盘" : "鼠标");
}

// HID 驱动回调：设备发来输入报告，或设备断开
void UsbInput::interface_event_cb(hid_host_device_handle_t handle,
                                  const hid_host_interface_event_t event, void* arg) {
    UsbInput* self = s_instance;
    if (self == nullptr) {
        return;
    }

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
        // 读取原始报文
        uint8_t data[64] = {0};
        size_t data_len = 0;
        if (hid_host_device_get_raw_input_report_data(handle, data, sizeof(data), &data_len) != ESP_OK) {
            return;
        }
        // 按设备类型分发
        hid_host_dev_params_t params;
        if (hid_host_device_get_params(handle, &params) != ESP_OK) {
            return;
        }
        if (params.proto == HID_PROTOCOL_KEYBOARD) {
            self->handle_keyboard_report(data, data_len);
        } else if (params.proto == HID_PROTOCOL_MOUSE) {
            self->handle_mouse_report(data, data_len);
        }
        break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "设备已拔出");
        // 通知主循环把所有触点抬起，避免手机上残留「一直按着」的手指
        self->push_event(InputEvent{.type = InputEvent::Type::Disconnected});
        self->prev_kbd_valid_ = false;
        hid_host_device_close(handle);
        break;

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "USB 传输错误");
        break;

    default:
        break;
    }
}

// 解析键盘报文并生成按键事件。
// boot 键盘报文固定 8 字节：
//   byte0     修饰键位图（Ctrl/Shift/Alt/GUI）
//   byte1     保留
//   byte2~7   最多 6 个同时按下的键码
void UsbInput::handle_keyboard_report(const uint8_t* data, size_t len) {
    if (len < 8) {
        return;
    }
    const uint8_t modifiers = data[0];
    const uint8_t* cur_slots = data + 2;
    const uint8_t* prev_slots = prev_kbd_ + 2;

    if (prev_kbd_valid_) {
        // —— 找出这一帧新按下的键：在当前帧里、不在上一帧里 ——
        for (size_t i = 0; i < 6; ++i) {
            const uint8_t code = cur_slots[i];
            // 0 表示空槽位；0x01 是「按键冲突」错误码，出现时整帧都不可信
            if (code == 0x00 || code == 0x01) {
                continue;
            }
            if (slots_contain(prev_slots, 6, code)) {
                continue;  // 上一帧就按着，不是新按下
            }
            // 同一个键码可能在多个槽位重复出现，只为第一次出现生成事件
            bool first = true;
            for (size_t j = 0; j < i; ++j) {
                if (cur_slots[j] == code) {
                    first = false;
                    break;
                }
            }
            if (first) {
                push_event(InputEvent{
                    .type = InputEvent::Type::Key,
                    .key = KeyEvent{.code = code, .pressed = true, .modifiers = modifiers},
                });
            }
        }

        // —— 找出这一帧松开的键：在上一帧里、不在当前帧里 ——
        for (size_t i = 0; i < 6; ++i) {
            const uint8_t code = prev_slots[i];
            if (code == 0x00 || code == 0x01) {
                continue;
            }
            if (slots_contain(cur_slots, 6, code)) {
                continue;  // 当前帧还按着，没有松开
            }
            bool first = true;
            for (size_t j = 0; j < i; ++j) {
                if (prev_slots[j] == code) {
                    first = false;
                    break;
                }
            }
            if (first) {
                push_event(InputEvent{
                    .type = InputEvent::Type::Key,
                    .key = KeyEvent{.code = code, .pressed = false, .modifiers = modifiers},
                });
            }
        }
    }

    // 记住这一帧，供下一帧对比
    memcpy(prev_kbd_, data, 8);
    prev_kbd_valid_ = true;
}

// 解析鼠标报文并生成鼠标事件。
// boot 鼠标报文 3~4 字节：
//   byte0  按键位图
//   byte1  X 相对位移（有符号）
//   byte2  Y 相对位移（有符号）
//   byte3  滚轮（有符号，有些鼠标没有这一字节）
void UsbInput::handle_mouse_report(const uint8_t* data, size_t len) {
    if (len < 3) {
        return;
    }
    MouseEvent ev;
    ev.buttons = data[0];
    ev.dx = static_cast<int8_t>(data[1]);
    ev.dy = static_cast<int8_t>(data[2]);
    ev.wheel = (len >= 4) ? static_cast<int8_t>(data[3]) : 0;

    push_event(InputEvent{.type = InputEvent::Type::Mouse, .mouse = ev});
}

// 把事件放进队列。队列满时直接丢弃，保证不阻塞驱动回调。
void UsbInput::push_event(const InputEvent& ev) {
    if (queue_ == nullptr) {
        return;
    }
    xQueueSend(queue_, &ev, 0);
}

// 安装 USB Host 库和 HID 驱动
esp_err_t UsbInput::init() {
    s_instance = this;

    queue_ = xQueueCreate(kEventQueueLen, sizeof(InputEvent));
    if (queue_ == nullptr) {
        ESP_LOGE(TAG, "创建事件队列失败");
        return ESP_ERR_NO_MEM;
    }

    // USB Host 库需要一个独立任务来处理底层事件，固定在核心 0 上
    BaseType_t created = xTaskCreatePinnedToCore(&UsbInput::usb_lib_task, "usb_events",
                                                 4096, nullptr, 2, nullptr, 0);
    if (created != pdTRUE) {
        ESP_LOGE(TAG, "创建 USB 事件任务失败");
        return ESP_ERR_NO_MEM;
    }
    // 给 USB 库一点时间完成安装
    vTaskDelay(pdMS_TO_TICKS(100));

    // HID 驱动配置：让它自己建后台任务处理报文收发
    const hid_host_driver_config_t hid_config = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = &UsbInput::device_event_cb,
        .callback_arg = nullptr,
    };
    esp_err_t err = hid_host_install(&hid_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "安装 HID 驱动失败: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "USB Host 输入就绪，等待键鼠接入");
    return ESP_OK;
}
