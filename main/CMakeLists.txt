# main 组件的构建描述
idf_component_register(
    SRCS
        "app_main.cpp"
        "mapper.cpp"
        "touch_report.cpp"
        "usb_input.cpp"
        "ble_output.cpp"
        "config_store.cpp"
        "web_config.cpp"
        "esp_hid_gap.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_hid          # 蓝牙 HID 设备（BLE HID Device）
        bt               # 蓝牙底层（bluedroid）
        usb              # USB Host 库
        driver           # GPIO 等外设驱动
        nvs_flash        # 配置持久化
        esp_wifi         # Wi-Fi AP，给配置页用
        esp_http_server  # 配置页的 HTTP 服务
        esp_netif        # 网络接口
        esp_event        # 事件循环
        json             # cJSON，解析配置请求
)
