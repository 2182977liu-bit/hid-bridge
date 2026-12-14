// web_config.hpp —— 网页配置：手机连上板子的热点，打开网页就能改映射
//
// 板子开一个 Wi-Fi 热点并跑一个极简 HTTP 服务：
//   GET  /            配置页面
//   GET  /api/config  读取当前配置（JSON）
//   POST /api/config  写入配置（JSON），校验通过后生效并存进 NVS
//
// 映射表在主循环和网页之间共享，所有读写都要先拿锁。

#pragma once

#include "esp_err.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mapper.hpp"

class WebConfig {
public:
    // 启动热点和 HTTP 服务。
    // mapper 是共享的映射层，lock 是保护它的互斥锁。
    esp_err_t start(Mapper* mapper, SemaphoreHandle_t lock, const char* ssid, const char* password);

    // 停止服务
    void stop();

private:
    static esp_err_t index_handler(httpd_req_t* req);
    static esp_err_t api_get_handler(httpd_req_t* req);
    static esp_err_t api_post_handler(httpd_req_t* req);

    // 把当前配置写成 JSON 字符串，返回长度。buf 至少要有 buf_size 字节。
    static size_t config_to_json(Mapper* mapper, char* buf, size_t buf_size);
    // 解析 JSON 并应用到映射层。成功返回 true。
    static bool apply_json(Mapper* mapper, const char* json, size_t len);

    Mapper* mapper_ = nullptr;
    SemaphoreHandle_t lock_ = nullptr;
    httpd_handle_t server_ = nullptr;

    static WebConfig* s_instance;
};
