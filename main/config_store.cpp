// config_store.cpp —— NVS 存取实现

#include "config_store.hpp"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "config_store";

namespace store {

// NVS 命名空间和键名
constexpr const char* kNamespace = "hidbridge";
constexpr const char* kKeyBindings = "map";
constexpr const char* kKeyView = "view";

esp_err_t init() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // 分区满了或者格式版本变了：擦掉重来。
        // 这会丢掉已保存的映射表，但比启动失败好。
        ESP_LOGW(TAG, "NVS 分区需要重建，擦除中");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

bool load_bindings(Binding* out, size_t max_count, size_t* count) {
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return false;  // 还没有这个命名空间，说明从没存过
    }

    // 第一步：查数据长度
    size_t len = 0;
    esp_err_t err = nvs_get_blob(handle, kKeyBindings, nullptr, &len);
    if (err != ESP_OK || len == 0) {
        nvs_close(handle);
        return false;
    }

    // 第二步：按实际长度读取
    const size_t entries = len / sizeof(Binding);
    if (entries > max_count) {
        ESP_LOGW(TAG, "存储的映射表有 %u 条，超过上限 %u 条，只取前 %u 条",
                 static_cast<unsigned>(entries), static_cast<unsigned>(max_count),
                 static_cast<unsigned>(max_count));
    }
    const size_t to_read = (entries > max_count) ? max_count : entries;
    size_t read_len = to_read * sizeof(Binding);
    err = nvs_get_blob(handle, kKeyBindings, out, &read_len);
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "读取映射表失败: %s", esp_err_to_name(err));
        return false;
    }
    *count = read_len / sizeof(Binding);
    return true;
}

bool save_bindings(const Binding* list, size_t count) {
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGE(TAG, "打开 NVS 失败");
        return false;
    }
    esp_err_t err = nvs_set_blob(handle, kKeyBindings, list, count * sizeof(Binding));
    if (err == ESP_OK) {
        // set_blob 只是写进缓存，必须 commit 才会真正落盘
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "保存映射表失败: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

bool load_view(ViewConfig* out) {
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t len = sizeof(ViewConfig);
    esp_err_t err = nvs_get_blob(handle, kKeyView, out, &len);
    nvs_close(handle);
    if (err != ESP_OK || len != sizeof(ViewConfig)) {
        return false;
    }
    return true;
}

bool save_view(const ViewConfig& view) {
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_blob(handle, kKeyView, &view, sizeof(ViewConfig));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
}

}  // namespace store
