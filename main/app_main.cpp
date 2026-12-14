// app_main.cpp —— 固件入口：把各个模块串起来
//
// 整条数据流：
//   键盘/鼠标 ──USB Host──> usb_input ──事件队列──> 主循环
//                                                       │
//                                              mapper（映射层）
//                                                       │
//                                              触点状态 ──> ble_output ──蓝牙──> 手机
//
// 主循环是唯一读写映射层和发送蓝牙报告的地方，
// 网页配置改映射表时通过互斥锁和主循环互斥。

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ble_output.hpp"
#include "config_store.hpp"
#include "keymap.hpp"
#include "mapper.hpp"
#include "touch_report.hpp"
#include "usb_input.hpp"
#include "web_config.hpp"

static const char* TAG = "app";

// 配置页热点的名字和密码。密码至少 8 位，否则会被当作开放网络。
constexpr const char* kApSsid = "HID-Bridge";
constexpr const char* kApPassword = "12345678";

// BOOT 按键：短按切换输出模式（触摸屏 / 鼠标）
constexpr gpio_num_t kModeButton = GPIO_NUM_0;

// 主循环周期：2 毫秒。触摸报告最多每秒 500 帧，
// 实际发送频率受蓝牙连接间隔限制（通常 100Hz 左右）。
constexpr TickType_t kLoopDelay = pdMS_TO_TICKS(2);

// —— 默认映射表 ——
// 这是第一次上电、NVS 里还没有配置时使用的示例映射。
// 坐标是按屏幕百分比写的，仅作演示，拿到手后请在配置页里按自己的界面重新设置。

// 把屏幕百分比换算成归一化坐标
constexpr uint16_t coord_from_pct(uint8_t percent) {
    return static_cast<uint16_t>(static_cast<uint32_t>(percent) * kCoordMax / 100);
}

// 生成一条键盘绑定（按住型）
constexpr Binding bind_key(uint8_t code, uint8_t finger, uint8_t x_pct, uint8_t y_pct) {
    Binding b{};
    b.source = Source::Keyboard;
    b.code = code;
    b.modifiers = 0;
    b.action = Action::Hold;
    b.finger = finger;
    b.x = coord_from_pct(x_pct);
    b.y = coord_from_pct(y_pct);
    b.tap_ms = 0;
    b.used = 1;
    return b;
}

// 生成一条鼠标按键绑定（按住型）
constexpr Binding bind_mouse(uint8_t button_bit, uint8_t finger, uint8_t x_pct, uint8_t y_pct) {
    Binding b = bind_key(0, finger, x_pct, y_pct);
    b.source = Source::MouseButton;
    b.code = button_bit;
    return b;
}

// 触点 0 留给鼠标视角，默认映射从触点 1 开始分配。
// 键码是 HID Usage ID：W=0x1A, A=0x04, S=0x16, D=0x07, 空格=0x2C, R=0x15
static const Binding kDefaultBindings[] = {
    bind_key(0x1A, 1, 30, 75),            // W  → 屏幕左下方
    bind_key(0x04, 2, 15, 85),            // A  → 左下方偏左
    bind_key(0x16, 3, 30, 90),            // S  → 左下方偏下
    bind_key(0x07, 4, 45, 85),            // D  → 左下方偏右
    bind_mouse(kMouseLeft, 5, 85, 75),    // 鼠标左键 → 右下方
    bind_key(0x2C, 6, 70, 60),            // 空格 → 右侧中部
    bind_key(0x15, 7, 55, 40),            // R  → 屏幕中上部
};
constexpr size_t kDefaultBindingCount = sizeof(kDefaultBindings) / sizeof(kDefaultBindings[0]);

// 初始化 BOOT 按键（内部上拉，按下为低电平）
static void init_mode_button() {
    const gpio_config_t cfg = {
        .pin_bit_mask = BIT64(kModeButton),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "HID Bridge 启动");

    // —— 1. 初始化存储，载入配置 ——
    ESP_ERROR_CHECK(store::init());

    // 映射层对象和它的互斥锁
    static Mapper mapper;
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    if (lock == nullptr) {
        ESP_LOGE(TAG, "创建互斥锁失败");
        return;
    }

    // 视角参数：先载入，因为映射表校验时要避开视角触点
    ViewConfig view = kDefaultView;
    if (store::load_view(&view)) {
        ESP_LOGI(TAG, "已载入视角参数");
    }
    if (!mapper.set_view(view)) {
        ESP_LOGW(TAG, "存储的视角参数非法，改用默认值");
        mapper.set_view(kDefaultView);
    }

    // 映射表
    Binding stored[kMaxBindings];
    size_t stored_count = 0;
    bool loaded = store::load_bindings(stored, kMaxBindings, &stored_count) &&
                  mapper.set_bindings(stored, stored_count);
    if (loaded) {
        ESP_LOGI(TAG, "已载入映射表，共 %u 条", static_cast<unsigned>(stored_count));
    } else {
        ESP_LOGI(TAG, "没有可用的存储配置，使用默认映射表");
        if (!mapper.set_bindings(kDefaultBindings, kDefaultBindingCount)) {
            ESP_LOGE(TAG, "默认映射表校验失败，设备将以无映射状态运行");
        }
    }

    // —— 2. 初始化蓝牙 HID 输出 ——
    static BleOutput ble;
    if (ble.init("HID Bridge") != ESP_OK) {
        ESP_LOGE(TAG, "蓝牙初始化失败");
        return;
    }

    // —— 3. 初始化 USB Host 输入 ——
    static UsbInput usb;
    if (usb.init() != ESP_OK) {
        ESP_LOGE(TAG, "USB Host 初始化失败");
        return;
    }

    // —— 4. 启动配置页 ——
    static WebConfig web;
    if (web.start(&mapper, lock, kApSsid, kApPassword) != ESP_OK) {
        // 配置页起不来不影响核心功能，只提示
        ESP_LOGE(TAG, "配置页启动失败，映射表只能通过重新烧录修改");
    }

    // —— 5. 主循环 ——
    init_mode_button();
    bool mouse_mode = false;          // 输出模式：false=触摸屏，true=鼠标
    bool prev_button = true;          // BOOT 键上一拍的状态
    bool prev_connected = false;      // 蓝牙上一拍的连接状态
    TouchPoint cur[kMaxFingers];      // 本拍要发送的触点状态
    TouchPoint prev[kMaxFingers];     // 上一拍发送的触点状态（鼠标模式算位移用）
    memset(cur, 0, sizeof(cur));
    memset(prev, 0, sizeof(prev));

    ESP_LOGI(TAG, "进入主循环，当前输出模式：%s", mouse_mode ? "鼠标" : "触摸屏");

    while (true) {
        bool changed = false;
        const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);

        // —— 5.1 取出所有输入事件，交给映射层 ——
        xSemaphoreTake(lock, portMAX_DELAY);

        InputEvent ev;
        while (xQueueReceive(usb.queue(), &ev, 0) == pdTRUE) {
            switch (ev.type) {
            case InputEvent::Type::Key:
                mapper.on_key(ev.key);
                break;
            case InputEvent::Type::Mouse:
                mapper.on_mouse(ev.mouse);
                break;
            case InputEvent::Type::Disconnected:
                // 设备被拔出：把触点全部抬起，否则手机上会残留按住的触点
                mapper.release_all();
                break;
            }
        }

        // 推进 Tap 型触点的定时器
        mapper.tick(now_ms);

        if (mapper.dirty()) {
            changed = true;
            memcpy(cur, mapper.fingers(), sizeof(cur));
            mapper.clear_dirty();
        }
        xSemaphoreGive(lock);

        // —— 5.2 蓝牙连接状态变化 ——
        const bool connected = ble.connected();
        if (connected && !prev_connected) {
            ESP_LOGI(TAG, "手机已连接");
            // 刚连接时先把所有触点抬起，避免手机端残留上次的状态
            xSemaphoreTake(lock, portMAX_DELAY);
            mapper.release_all();
            memcpy(cur, mapper.fingers(), sizeof(cur));
            xSemaphoreGive(lock);
            changed = true;
            memset(prev, 0, sizeof(prev));
        } else if (!connected && prev_connected) {
            ESP_LOGI(TAG, "手机已断开");
            xSemaphoreTake(lock, portMAX_DELAY);
            mapper.release_all();
            xSemaphoreGive(lock);
        }
        prev_connected = connected;

        // —— 5.3 BOOT 键切换输出模式 ——
        const bool button = gpio_get_level(kModeButton) != 0;
        if (prev_button && !button) {
            // 检测到下降沿：切换模式
            mouse_mode = !mouse_mode;
            ESP_LOGI(TAG, "切换输出模式：%s", mouse_mode ? "鼠标（保底）" : "触摸屏");
            // 切换前把触点全部抬起，并清空鼠标模式的位移基准
            xSemaphoreTake(lock, portMAX_DELAY);
            mapper.release_all();
            memcpy(cur, mapper.fingers(), sizeof(cur));
            xSemaphoreGive(lock);
            memset(prev, 0, sizeof(prev));
            changed = true;
        }
        prev_button = button;

        // —— 5.4 发送报告 ——
        if (changed && connected) {
            esp_err_t err;
            if (mouse_mode) {
                err = ble.send_mouse(build_mouse_frame(prev, cur));
            } else {
                err = ble.send_digitizer(cur);
            }
            if (err != ESP_OK) {
                // 发送失败不致命，下一拍会重试
                ESP_LOGD(TAG, "发送报告失败: %s", esp_err_to_name(err));
            }
            memcpy(prev, cur, sizeof(prev));
        }

        vTaskDelay(kLoopDelay);
    }
}
