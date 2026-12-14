// config_store.hpp —— 配置持久化：把映射表和视角参数存进 NVS
//
// NVS 是 ESP32 上断电不丢的键值存储。映射表以二进制形式整体存取，
// 固件升级后数据仍然保留。

#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "keymap.hpp"

namespace store {

// 初始化 NVS。分区损坏或版本不兼容时会自动擦除重建。
esp_err_t init();

// 读取映射表。成功返回 true，并通过 count 返回实际条数。
// 没有存过配置时返回 false。
bool load_bindings(Binding* out, size_t max_count, size_t* count);

// 保存映射表。成功返回 true。
bool save_bindings(const Binding* list, size_t count);

// 读取鼠标视角参数。没有存过时返回 false。
bool load_view(ViewConfig* out);

// 保存鼠标视角参数。
bool save_view(const ViewConfig& view);

}  // namespace store
