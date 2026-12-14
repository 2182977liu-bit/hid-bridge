// web_config.cpp —— 热点 + HTTP 配置服务实现

#include "web_config.hpp"

#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "config_store.hpp"

static const char* TAG = "web_config";

WebConfig* WebConfig::s_instance = nullptr;

// —— 配置页面 ——
// 单文件页面，样式和脚本都内联，不依赖任何外部资源（手机连的是板子自己的热点，没有外网）。
static const char kIndexHtml[] = R"html(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HID Bridge 配置</title>
<style>
  body{font-family:-apple-system,system-ui,sans-serif;margin:0;padding:16px;background:#f5f5f7;color:#1d1d1f}
  h1{font-size:20px;margin:0 0 4px}
  .hint{color:#6e6e73;font-size:13px;margin-bottom:16px}
  .card{background:#fff;border-radius:12px;padding:14px;margin-bottom:14px}
  .card h2{font-size:15px;margin:0 0 10px}
  table{width:100%;border-collapse:collapse;font-size:13px}
  th,td{text-align:left;padding:6px 4px;border-bottom:1px solid #e8e8ed}
  th{color:#6e6e73;font-weight:500}
  label{display:block;font-size:12px;color:#6e6e73;margin:8px 0 2px}
  input,select{width:100%;box-sizing:border-box;padding:8px;border:1px solid #d2d2d7;border-radius:8px;font-size:14px}
  .row{display:flex;gap:8px}
  .row>div{flex:1}
  button{background:#0071e3;color:#fff;border:0;border-radius:8px;padding:10px 14px;font-size:14px;margin-top:12px}
  button.ghost{background:#e8e8ed;color:#1d1d1f;padding:4px 8px;font-size:12px;margin:0}
  .msg{font-size:13px;margin-top:10px}
</style>
</head>
<body>
<h1>HID Bridge 配置</h1>
<div class="hint">坐标用屏幕百分比填写，0~100。修改后点「保存」立即生效并写入板子。</div>

<div class="card">
  <h2>当前绑定</h2>
  <table id="tbl"><thead><tr><th>来源</th><th>键码</th><th>触点</th><th>X%</th><th>Y%</th><th>动作</th><th></th></tr></thead><tbody></tbody></table>
  <div class="msg" id="empty">还没有绑定，在下面添加。</div>
</div>

<div class="card">
  <h2>添加绑定</h2>
  <div class="row">
    <div><label>来源</label><select id="src">
      <option value="key">键盘按键</option>
      <option value="mouse1">鼠标左键</option>
      <option value="mouse2">鼠标右键</option>
      <option value="mouse3">鼠标中键</option>
    </select></div>
    <div><label>常用键</label><select id="preset" onchange="document.getElementById('code').value=this.value">
      <option value="">自定义</option>
      <option value="4">A</option><option value="5">B</option><option value="6">C</option>
      <option value="7">D</option><option value="8">E</option><option value="9">F</option>
      <option value="17">N</option><option value="22">S</option><option value="26">W</option>
      <option value="27">X</option><option value="44">空格</option><option value="40">回车</option>
      <option value="41">Esc</option><option value="42">退格</option><option value="43">Tab</option>
      <option value="57">CapsLock</option><option value="58">F1</option><option value="59">F2</option>
      <option value="79">→</option><option value="80">←</option><option value="81">↓</option><option value="82">↑</option>
    </select></div>
  </div>
  <div class="row">
    <div><label>键码（HID Usage，鼠标来源可留空）</label><input id="code" type="number" min="0" max="255" value="0"></div>
    <div><label>修饰键（Ctrl=1 Shift=2 Alt=4，组合可相加，0 为不限）</label><input id="mods" type="number" min="0" max="255" value="0"></div>
  </div>
  <div class="row">
    <div><label>占用触点（0~7）</label><input id="finger" type="number" min="0" max="7" value="1"></div>
    <div><label>动作</label><select id="action">
      <option value="hold">按住</option><option value="tap">点按</option><option value="toggle">开关</option>
    </select></div>
  </div>
  <div class="row">
    <div><label>X 百分比</label><input id="x" type="number" min="0" max="100" step="0.1" value="50"></div>
    <div><label>Y 百分比</label><input id="y" type="number" min="0" max="100" step="0.1" value="50"></div>
    <div><label>点按时长 ms</label><input id="tapms" type="number" min="0" max="5000" value="60"></div>
  </div>
  <button onclick="addBinding()">添加到列表</button>
</div>

<div class="card">
  <h2>鼠标视角</h2>
  <div class="row">
    <div><label>启用</label><select id="venabled"><option value="1">是</option><option value="0">否</option></select></div>
    <div><label>占用触点</label><input id="vfinger" type="number" min="0" max="7" value="0"></div>
    <div><label>灵敏度</label><input id="vsens" type="number" min="1" max="200" value="8"></div>
  </div>
  <div class="row">
    <div><label>起始 X%</label><input id="vx" type="number" min="0" max="100" step="0.1" value="73"></div>
    <div><label>起始 Y%</label><input id="vy" type="number" min="0" max="100" step="0.1" value="49"></div>
  </div>
  <button onclick="save()">保存</button>
  <div class="msg" id="msg"></div>
</div>

<script>
const MAX = 10239;           // 固件里的归一化坐标上限
let cfg = {view:{}, bindings:[]};

// 百分比和归一化坐标互转
const toCoord = p => Math.round(Math.max(0, Math.min(100, p)) / 100 * MAX);
const toPct = c => Math.round(c / MAX * 1000) / 10;

// 把键码显示成好认的名字
function keyName(b){
  if (b.source !== 'key') return {mouse1:'鼠标左键', mouse2:'鼠标右键', mouse3:'鼠标中键'}[b.source];
  return b.code + (b.modifiers ? ' (修饰 ' + b.modifiers + ')' : '');
}

function render(){
  const tb = document.querySelector('#tbl tbody');
  tb.innerHTML = '';
  cfg.bindings.forEach((b, i) => {
    const tr = document.createElement('tr');
    tr.innerHTML = '<td>' + (b.source === 'key' ? '键盘' : '鼠标') + '</td><td>' + keyName(b) +
      '</td><td>' + b.finger + '</td><td>' + toPct(b.x) + '</td><td>' + toPct(b.y) +
      '</td><td>' + {hold:'按住', tap:'点按', toggle:'开关'}[b.action] +
      '</td><td><button class="ghost" onclick="del(' + i + ')">删除</button></td>';
    tb.appendChild(tr);
  });
  document.getElementById('empty').style.display = cfg.bindings.length ? 'none' : 'block';
  const v = cfg.view;
  document.getElementById('venabled').value = v.enabled ? '1' : '0';
  document.getElementById('vfinger').value = v.finger;
  document.getElementById('vsens').value = v.sens;
  document.getElementById('vx').value = toPct(v.anchor_x);
  document.getElementById('vy').value = toPct(v.anchor_y);
}

async function load(){
  const r = await fetch('/api/config');
  cfg = await r.json();
  render();
}

function addBinding(){
  const src = document.getElementById('src').value;
  cfg.bindings.push({
    source: src,
    code: src === 'key' ? parseInt(document.getElementById('code').value || '0') : 0,
    modifiers: src === 'key' ? parseInt(document.getElementById('mods').value || '0') : 0,
    action: document.getElementById('action').value,
    finger: parseInt(document.getElementById('finger').value || '0'),
    x: toCoord(parseFloat(document.getElementById('x').value || '0')),
    y: toCoord(parseFloat(document.getElementById('y').value || '0')),
    tap_ms: parseInt(document.getElementById('tapms').value || '0')
  });
  render();
}

function del(i){ cfg.bindings.splice(i, 1); render(); }

async function save(){
  const v = cfg.view;
  v.enabled = document.getElementById('venabled').value === '1';
  v.finger = parseInt(document.getElementById('vfinger').value || '0');
  v.sens = parseInt(document.getElementById('vsens').value || '8');
  v.anchor_x = toCoord(parseFloat(document.getElementById('vx').value || '0'));
  v.anchor_y = toCoord(parseFloat(document.getElementById('vy').value || '0'));
  const r = await fetch('/api/config', {method:'POST', body: JSON.stringify(cfg)});
  const t = await r.text();
  document.getElementById('msg').textContent = r.ok ? '已保存并生效' : ('保存失败：' + t);
  if (r.ok) load();
}

load();
</script>
</body>
</html>
)html";

// —— JSON 序列化 ——
// 把当前配置写成 JSON 字符串，返回写入的字节数（不含结尾的 0）。
size_t WebConfig::config_to_json(Mapper* mapper, char* buf, size_t buf_size) {
    cJSON* root = cJSON_CreateObject();

    // 视角参数
    const ViewConfig& v = mapper->view();
    cJSON* view = cJSON_CreateObject();
    cJSON_AddNumberToObject(view, "finger", v.finger);
    cJSON_AddNumberToObject(view, "anchor_x", v.anchor_x);
    cJSON_AddNumberToObject(view, "anchor_y", v.anchor_y);
    cJSON_AddNumberToObject(view, "sens", v.sens);
    cJSON_AddBoolToObject(view, "enabled", v.enabled != 0);
    cJSON_AddItemToObject(root, "view", view);

    // 绑定列表
    cJSON* arr = cJSON_CreateArray();
    const Binding* list = mapper->bindings();
    for (size_t i = 0; i < mapper->binding_count(); ++i) {
        const Binding& b = list[i];
        if (!b.used) {
            continue;
        }
        cJSON* item = cJSON_CreateObject();
        // 来源：键盘 / 鼠标的三个键
        const char* src = "key";
        if (b.source == Source::MouseButton) {
            src = (b.code == kMouseLeft) ? "mouse1" : (b.code == kMouseRight) ? "mouse2" : "mouse3";
        }
        const char* act = (b.action == Action::Hold) ? "hold"
                          : (b.action == Action::Tap) ? "tap" : "toggle";
        cJSON_AddStringToObject(item, "source", src);
        cJSON_AddNumberToObject(item, "code", b.code);
        cJSON_AddNumberToObject(item, "modifiers", b.modifiers);
        cJSON_AddStringToObject(item, "action", act);
        cJSON_AddNumberToObject(item, "finger", b.finger);
        cJSON_AddNumberToObject(item, "x", b.x);
        cJSON_AddNumberToObject(item, "y", b.y);
        cJSON_AddNumberToObject(item, "tap_ms", b.tap_ms);
        cJSON_AddItemToArray(arr, item);
    }
    cJSON_AddItemToObject(root, "bindings", arr);

    // 生成字符串。cJSON_PrintUnformatted 返回的内存要手动释放。
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == nullptr) {
        buf[0] = '\0';
        return 0;
    }
    size_t len = strlen(text);
    if (len >= buf_size) {
        len = buf_size - 1;  // 放不下就截断，至少保证字符串完整结束
    }
    memcpy(buf, text, len);
    buf[len] = '\0';
    free(text);
    return len;
}

// —— JSON 反序列化并应用 ——
bool WebConfig::apply_json(Mapper* mapper, const char* json, size_t len) {
    cJSON* root = cJSON_ParseWithLength(json, len);
    if (root == nullptr) {
        ESP_LOGE(TAG, "JSON 解析失败");
        return false;
    }

    bool ok = true;

    // —— 视角参数 ——
    const cJSON* view = cJSON_GetObjectItem(root, "view");
    if (view != nullptr) {
        ViewConfig v = kDefaultView;
        const cJSON* f = cJSON_GetObjectItem(view, "finger");
        const cJSON* ax = cJSON_GetObjectItem(view, "anchor_x");
        const cJSON* ay = cJSON_GetObjectItem(view, "anchor_y");
        const cJSON* s = cJSON_GetObjectItem(view, "sens");
        const cJSON* e = cJSON_GetObjectItem(view, "enabled");
        if (f != nullptr) v.finger = static_cast<uint8_t>(cJSON_GetNumberValue(f));
        if (ax != nullptr) v.anchor_x = static_cast<uint16_t>(cJSON_GetNumberValue(ax));
        if (ay != nullptr) v.anchor_y = static_cast<uint16_t>(cJSON_GetNumberValue(ay));
        if (s != nullptr) v.sens = static_cast<uint16_t>(cJSON_GetNumberValue(s));
        if (e != nullptr) v.enabled = cJSON_IsTrue(e) ? 1 : 0;

        // 视角触点如果和某个绑定冲突，先把视角关掉再试，
        // 这样用户可以先把视角腾出来给按键用。
        if (!mapper->set_view(v)) {
            ESP_LOGW(TAG, "视角参数被拒绝（触点冲突或越界），保持原值");
            ok = false;
        } else {
            store::save_view(v);
        }
    }

    // —— 绑定列表 ——
    const cJSON* arr = cJSON_GetObjectItem(root, "bindings");
    if (cJSON_IsArray(arr)) {
        Binding list[kMaxBindings];
        memset(list, 0, sizeof(list));
        size_t count = 0;

        const int n = cJSON_GetArraySize(arr);
        for (int i = 0; i < n && count < kMaxBindings; ++i) {
            const cJSON* item = cJSON_GetArrayItem(arr, i);
            if (item == nullptr) {
                continue;
            }
            Binding b;
            memset(&b, 0, sizeof(b));

            // 来源
            const cJSON* src = cJSON_GetObjectItem(item, "source");
            const char* src_str = cJSON_IsString(src) ? cJSON_GetStringValue(src) : "key";
            if (strcmp(src_str, "mouse1") == 0) {
                b.source = Source::MouseButton;
                b.code = kMouseLeft;
            } else if (strcmp(src_str, "mouse2") == 0) {
                b.source = Source::MouseButton;
                b.code = kMouseRight;
            } else if (strcmp(src_str, "mouse3") == 0) {
                b.source = Source::MouseButton;
                b.code = kMouseMiddle;
            } else {
                b.source = Source::Keyboard;
                const cJSON* code = cJSON_GetObjectItem(item, "code");
                b.code = static_cast<uint8_t>(cJSON_GetNumberValue(code));
            }

            // 动作
            const cJSON* act = cJSON_GetObjectItem(item, "action");
            const char* act_str = cJSON_IsString(act) ? cJSON_GetStringValue(act) : "hold";
            if (strcmp(act_str, "tap") == 0) {
                b.action = Action::Tap;
            } else if (strcmp(act_str, "toggle") == 0) {
                b.action = Action::Toggle;
            } else {
                b.action = Action::Hold;
            }

            // 其余数值字段
            const cJSON* mods = cJSON_GetObjectItem(item, "modifiers");
            const cJSON* finger = cJSON_GetObjectItem(item, "finger");
            const cJSON* x = cJSON_GetObjectItem(item, "x");
            const cJSON* y = cJSON_GetObjectItem(item, "y");
            const cJSON* tapms = cJSON_GetObjectItem(item, "tap_ms");
            b.modifiers = (mods != nullptr) ? static_cast<uint8_t>(cJSON_GetNumberValue(mods)) : 0;
            b.finger = (finger != nullptr) ? static_cast<uint8_t>(cJSON_GetNumberValue(finger)) : 0;
            b.x = (x != nullptr) ? static_cast<uint16_t>(cJSON_GetNumberValue(x)) : 0;
            b.y = (y != nullptr) ? static_cast<uint16_t>(cJSON_GetNumberValue(y)) : 0;
            b.tap_ms = (tapms != nullptr) ? static_cast<uint16_t>(cJSON_GetNumberValue(tapms)) : 0;
            b.used = 1;

            list[count++] = b;
        }

        if (mapper->set_bindings(list, count)) {
            store::save_bindings(list, count);
            ESP_LOGI(TAG, "映射表已更新，共 %u 条", static_cast<unsigned>(count));
        } else {
            ESP_LOGE(TAG, "映射表被拒绝（触点冲突或数据越界），保持原值");
            ok = false;
        }
    }

    cJSON_Delete(root);
    return ok;
}

// —— HTTP 处理函数 ——

// GET / ：返回配置页面
esp_err_t WebConfig::index_handler(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kIndexHtml, HTTPD_RESP_USE_STRLEN);
}

// GET /api/config ：返回当前配置的 JSON
esp_err_t WebConfig::api_get_handler(httpd_req_t* req) {
    WebConfig* self = s_instance;
    if (self == nullptr || self->mapper_ == nullptr) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "服务未就绪");
        return ESP_FAIL;
    }

    char buf[4096];
    size_t len = 0;
    // 读映射层时加锁，避免主循环同时在改触点状态
    xSemaphoreTake(self->lock_, portMAX_DELAY);
    len = config_to_json(self->mapper_, buf, sizeof(buf));
    xSemaphoreGive(self->lock_);

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_send(req, buf, len);
}

// POST /api/config ：接收新配置
esp_err_t WebConfig::api_post_handler(httpd_req_t* req) {
    WebConfig* self = s_instance;
    if (self == nullptr || self->mapper_ == nullptr) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "服务未就绪");
        return ESP_FAIL;
    }

    // 读取请求体。上限 4KB，64 条绑定足够。
    char buf[4096];
    size_t total = 0;
    while (total < sizeof(buf) - 1) {
        int ret = httpd_req_recv(req, buf + total, sizeof(buf) - 1 - total);
        if (ret <= 0) {
            break;
        }
        total += static_cast<size_t>(ret);
    }
    buf[total] = '\0';

    if (total == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "请求体为空");
        return ESP_FAIL;
    }

    bool ok;
    xSemaphoreTake(self->lock_, portMAX_DELAY);
    ok = apply_json(self->mapper_, buf, total);
    xSemaphoreGive(self->lock_);

    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    if (!ok) {
        // 400 让页面能显示失败原因
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_sendstr(req, "配置被拒绝：触点冲突或数值越界");
        return ESP_FAIL;
    }
    httpd_resp_sendstr(req, "ok");
    return ESP_OK;
}

// —— 启动 ——

esp_err_t WebConfig::start(Mapper* mapper, SemaphoreHandle_t lock,
                           const char* ssid, const char* password) {
    s_instance = this;
    mapper_ = mapper;
    lock_ = lock;

    // —— 初始化网络栈并创建 AP 接口 ——
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "网络栈初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        // ESP_ERR_INVALID_STATE 表示事件循环已经创建过，可以忽略
        ESP_LOGE(TAG, "创建事件循环失败: %s", esp_err_to_name(err));
        return err;
    }
    esp_netif_create_default_wifi_ap();

    // —— 配置 Wi-Fi 热点 ——
    wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_init);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi 初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t wifi_config = {};
    strncpy(reinterpret_cast<char*>(wifi_config.ap.ssid), ssid, sizeof(wifi_config.ap.ssid) - 1);
    wifi_config.ap.ssid_len = static_cast<uint8_t>(strlen(ssid));
    strncpy(reinterpret_cast<char*>(wifi_config.ap.password), password,
            sizeof(wifi_config.ap.password) - 1);
    wifi_config.ap.max_connection = 4;
    // WPA2 密码至少 8 位；密码为空时改用开放网络
    wifi_config.ap.authmode = (strlen(password) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_AP, &wifi_config);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "启动热点失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "热点已启动：SSID=%s 密码=%s", ssid, password);

    // —— 启动 HTTP 服务 ——
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 4;
    err = httpd_start(&server_, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "启动 HTTP 服务失败: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t index_uri;
    index_uri.uri = "/";
    index_uri.method = HTTP_GET;
    index_uri.handler = &WebConfig::index_handler;
    index_uri.user_ctx = nullptr;
    httpd_register_uri_handler(server_, &index_uri);

    httpd_uri_t get_uri;
    get_uri.uri = "/api/config";
    get_uri.method = HTTP_GET;
    get_uri.handler = &WebConfig::api_get_handler;
    get_uri.user_ctx = nullptr;
    httpd_register_uri_handler(server_, &get_uri);

    httpd_uri_t post_uri;
    post_uri.uri = "/api/config";
    post_uri.method = HTTP_POST;
    post_uri.handler = &WebConfig::api_post_handler;
    post_uri.user_ctx = nullptr;
    httpd_register_uri_handler(server_, &post_uri);

    ESP_LOGI(TAG, "配置页就绪：手机连上热点后访问 http://192.168.4.1/");
    return ESP_OK;
}

void WebConfig::stop() {
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
    }
    esp_wifi_stop();
    esp_wifi_deinit();
}
