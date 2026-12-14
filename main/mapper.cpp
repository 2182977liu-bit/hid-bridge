// mapper.cpp —— 映射层实现
// 全部逻辑都是纯 C++，不碰硬件，方便在电脑上跑单元测试。

#include "mapper.hpp"

#include <string.h>

namespace {

// 把坐标夹到合法范围内。HID 报告里 X/Y 的逻辑范围是 0~kCoordMax，越界值会被手机当成屏幕外。
inline uint16_t clamp_coord(int32_t v) {
    if (v < 0) return 0;
    if (v > static_cast<int32_t>(kCoordMax)) return kCoordMax;
    return static_cast<uint16_t>(v);
}

}  // namespace

Mapper::Mapper()
    : binding_count_(0), view_(kDefaultView), prev_buttons_(0), dirty_(false) {
    memset(bindings_, 0, sizeof(bindings_));
    memset(fingers_, 0, sizeof(fingers_));
    memset(tap_pending_, 0, sizeof(tap_pending_));
    memset(tap_ms_, 0, sizeof(tap_ms_));
    memset(tap_armed_, 0, sizeof(tap_armed_));
    memset(tap_deadline_, 0, sizeof(tap_deadline_));
}

// 载入映射表。先整体校验，全部通过才写入，避免写了一半才发现冲突。
bool Mapper::set_bindings(const Binding* list, size_t count) {
    if (list == nullptr && count > 0) {
        return false;
    }
    if (count > kMaxBindings) {
        return false;
    }

    // occupied[i] 记录触点 i 是否已被占用。视角触点默认算作已占用。
    bool occupied[kMaxFingers] = {false};
    if (view_.enabled) {
        occupied[view_.finger] = true;
    }

    // 第一遍：逐条校验
    for (size_t i = 0; i < count; ++i) {
        const Binding& b = list[i];
        if (!b.used) {
            continue;
        }
        // 触点编号必须在合法范围内
        if (b.finger >= kMaxFingers) {
            return false;
        }
        // 同一触点只能被一个绑定占用
        if (occupied[b.finger]) {
            return false;
        }
        // 坐标不能超出归一化范围
        if (b.x > kCoordMax || b.y > kCoordMax) {
            return false;
        }
        // 动作类型必须是已定义的枚举值
        if (b.action != Action::Hold && b.action != Action::Tap && b.action != Action::Toggle) {
            return false;
        }
        // 来源必须是已定义的枚举值
        if (b.source != Source::Keyboard && b.source != Source::MouseButton) {
            return false;
        }
        occupied[b.finger] = true;
    }

    // 第二遍：校验通过，整体写入
    memset(bindings_, 0, sizeof(bindings_));
    binding_count_ = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!list[i].used) {
            continue;
        }
        bindings_[binding_count_++] = list[i];
    }
    return true;
}

// 载入鼠标视角参数。视角触点不能和已有绑定抢同一个触点编号。
bool Mapper::set_view(const ViewConfig& view) {
    if (view.finger >= kMaxFingers) {
        return false;
    }
    if (view.anchor_x > kCoordMax || view.anchor_y > kCoordMax) {
        return false;
    }
    if (view.enabled) {
        for (size_t i = 0; i < binding_count_; ++i) {
            if (bindings_[i].used && bindings_[i].finger == view.finger) {
                return false;  // 和已有绑定冲突
            }
        }
    }
    view_ = view;
    return true;
}

// 按键码和修饰键查找绑定。
// 规则：绑定里 modifiers 为 0 表示「不关心修饰键」，只要键码对就匹配；
// 否则要求修饰键位图完全一致（例如 Ctrl+某键 的组合键绑定）。
const Binding* Mapper::find_key_binding(uint8_t code, uint8_t modifiers) const {
    for (size_t i = 0; i < binding_count_; ++i) {
        const Binding& b = bindings_[i];
        if (!b.used || b.source != Source::Keyboard) {
            continue;
        }
        if (b.code != code) {
            continue;
        }
        if (b.modifiers != 0 && b.modifiers != modifiers) {
            continue;
        }
        return &b;
    }
    return nullptr;
}

// 按鼠标按键位查找绑定。
const Binding* Mapper::find_mouse_binding(uint8_t button_bit) const {
    for (size_t i = 0; i < binding_count_; ++i) {
        const Binding& b = bindings_[i];
        if (!b.used || b.source != Source::MouseButton) {
            continue;
        }
        if (b.code == button_bit) {
            return &b;
        }
    }
    return nullptr;
}

// 触发一次 Tap：触点按下并登记时长，具体截止时间由 tick() 根据当前时间设定。
void Mapper::arm_tap(uint8_t finger, uint16_t ms) {
    tap_pending_[finger] = true;
    tap_ms_[finger] = ms;
    tap_armed_[finger] = false;  // 重新计时：上一次没结束的 Tap 作废
}

// 处理键盘事件。
bool Mapper::on_key(const KeyEvent& ev) {
    const Binding* b = find_key_binding(ev.code, ev.modifiers);
    if (b == nullptr) {
        return false;  // 这个键没有绑定，忽略
    }

    TouchPoint& p = fingers_[b->finger];
    bool changed = false;

    switch (b->action) {
    case Action::Hold:
        // 按住型：按下→触点按下，松开→触点抬起
        if (ev.pressed && !p.down) {
            p.x = b->x;
            p.y = b->y;
            p.down = true;
            changed = true;
        } else if (!ev.pressed && p.down) {
            p.down = false;
            changed = true;
        }
        break;

    case Action::Tap:
        // 点按型：按下瞬间触发，松开事件忽略，交给 tick() 自动抬起
        if (ev.pressed) {
            p.x = b->x;
            p.y = b->y;
            if (!p.down) {
                p.down = true;
                changed = true;
            }
            arm_tap(b->finger, b->tap_ms);
        }
        break;

    case Action::Toggle:
        // 开关型：只在按下瞬间翻转一次，松开不处理
        if (ev.pressed) {
            p.x = b->x;
            p.y = b->y;
            p.down = !p.down;
            changed = true;
        }
        break;
    }

    if (changed) {
        dirty_ = true;
    }
    return changed;
}

// 处理鼠标事件：鼠标按键走绑定表，鼠标移动驱动视角触点。
bool Mapper::on_mouse(const MouseEvent& ev) {
    bool changed = false;

    // —— 鼠标按键：逐位对比上一帧状态，得出按下/抬起 ——
    const uint8_t pressed_bits = ev.buttons & ~prev_buttons_;
    const uint8_t released_bits = prev_buttons_ & ~ev.buttons;
    prev_buttons_ = ev.buttons;

    for (uint8_t bit = 0x01; bit != 0; bit <<= 1) {
        const bool pressed = (pressed_bits & bit) != 0;
        const bool released = (released_bits & bit) != 0;
        if (!pressed && !released) {
            continue;  // 这一位没变化
        }
        const Binding* b = find_mouse_binding(bit);
        if (b == nullptr) {
            continue;
        }

        TouchPoint& p = fingers_[b->finger];
        switch (b->action) {
        case Action::Hold:
            if (pressed && !p.down) {
                p.x = b->x;
                p.y = b->y;
                p.down = true;
                changed = true;
            } else if (released && p.down) {
                p.down = false;
                changed = true;
            }
            break;
        case Action::Tap:
            if (pressed) {
                p.x = b->x;
                p.y = b->y;
                if (!p.down) {
                    p.down = true;
                    changed = true;
                }
                arm_tap(b->finger, b->tap_ms);
            }
            break;
        case Action::Toggle:
            if (pressed) {
                p.x = b->x;
                p.y = b->y;
                p.down = !p.down;
                changed = true;
            }
            break;
        }
    }

    // —— 鼠标移动：驱动视角触点拖动 ——
    if (view_.enabled && (ev.dx != 0 || ev.dy != 0)) {
        TouchPoint& v = fingers_[view_.finger];
        if (!v.down) {
            // 第一次移动时把触点放到锚点位置并按下
            v.x = view_.anchor_x;
            v.y = view_.anchor_y;
            v.down = true;
            changed = true;
        }
        // 位移 = 鼠标计数 × 灵敏度，夹到屏幕范围内。
        // 注意：拖到屏幕边缘后触点会停在边缘不再移动，真实触屏也是这样，
        // 需要用户把鼠标往回带才能继续转视角。
        const int32_t nx = static_cast<int32_t>(v.x) + static_cast<int32_t>(ev.dx) * view_.sens;
        const int32_t ny = static_cast<int32_t>(v.y) + static_cast<int32_t>(ev.dy) * view_.sens;
        const uint16_t cx = clamp_coord(nx);
        const uint16_t cy = clamp_coord(ny);
        if (cx != v.x || cy != v.y) {
            v.x = cx;
            v.y = cy;
            changed = true;
        }
    }

    if (changed) {
        dirty_ = true;
    }
    return changed;
}

// 推进定时器：给刚触发的 Tap 设定截止时间，并把到期的 Tap 型触点释放掉。
bool Mapper::tick(uint32_t now_ms) {
    bool changed = false;

    for (size_t i = 0; i < kMaxFingers; ++i) {
        // 刚触发、还没设定截止时间：按当前时间设定
        if (tap_pending_[i]) {
            tap_pending_[i] = false;
            // 至少 1ms，避免 tap_ms 为 0 时触点还没上报就抬起
            const uint16_t ms = tap_ms_[i] > 0 ? tap_ms_[i] : 1;
            tap_deadline_[i] = now_ms + ms;
            tap_armed_[i] = true;
        }
        // 已设定截止时间：到期就释放触点
        // 用有符号差值比较，毫秒计数回绕时也不会出错
        if (tap_armed_[i] && static_cast<int32_t>(now_ms - tap_deadline_[i]) >= 0) {
            tap_armed_[i] = false;
            if (fingers_[i].down) {
                fingers_[i].down = false;
                changed = true;
            }
        }
    }

    if (changed) {
        dirty_ = true;
    }
    return changed;
}

// 全部触点抬起。蓝牙断开或 USB 设备拔出时调用，
// 否则手机上会残留「一直按着」的手指，表现为界面卡住或角色一直走。
void Mapper::release_all() {
    for (size_t i = 0; i < kMaxFingers; ++i) {
        fingers_[i].down = false;
        tap_pending_[i] = false;
        tap_armed_[i] = false;
    }
    prev_buttons_ = 0;
    dirty_ = true;
}
