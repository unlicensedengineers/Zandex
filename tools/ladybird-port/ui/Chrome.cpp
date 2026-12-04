// The browser window on the desktop's UI library (see Chrome.h). Compiled with
// tools/ladybird-port's copy of its headers, on mlibc and libc++.
#include "Chrome.h"

#include <cstdio>
#include <cstring>
#include <ui/clipboard.hpp>
#include <ui/controls.hpp>
#include <ui/dialogs.hpp>
#include <ui/theme.hpp>
#include <ui/window.hpp>

namespace {

constexpr int kTabHeight = 36;
constexpr int kMaxTabs = 64;

void copy(char* out, std::size_t size, const char* text) {
    std::snprintf(out, size, "%s", text ? text : "");
}

// The fonts hold ASCII: a run of other characters is drawn as one dot.
void ascii(char* out, std::size_t size, const char* text) {
    std::size_t n = 0;
    bool run = false;
    for (const char* p = text ? text : ""; *p && n + 1 < size; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c >= 32 && c < 127) {
            out[n++] = *p;
            run = false;
        } else if (!run) {
            out[n++] = c < 32 ? ' ' : '.';
            run = true;
        }
    }
    out[n] = '\0';
}

class Win;

// ---- the tabs ------------------------------------------------------------------

class TabStrip : public ui::Control {
public:
    using ui::Control::Control;

    Chrome::Delegate* delegate = nullptr;

    void load() {
        close_.load_svg("/System/Assets/icons/close.svg", 12, 12);
        close_.tint(ui::theme().textDim);
        plus_.load_svg("/System/Assets/icons/plus.svg", 16, 16);
        plus_.tint(ui::theme().textDim);
    }

    void set(const char* const* titles, int count, int active) {
        count_ = count < kMaxTabs ? count : kMaxTabs;
        for (int i = 0; i < count_; ++i) {
            ascii(titles_[i], sizeof(titles_[i]), titles[i]);
        }
        active_ = active;
        invalidate();
    }

protected:
    static constexpr int kPlus = -2, kNone = -1;

    int tab_width() const {
        const int room = bounds().width - 16 - 40;
        const int each = count_ > 0 ? room / count_ : 0;
        return each > 220 ? 220 : each < 48 ? 48 : each;
    }
    ui::Rect tab(int i) const { return { 8 + i * tab_width(), 4, tab_width() - 4, bounds().height - 4 }; }
    ui::Rect close_rect(int i) const {
        const ui::Rect t = tab(i);
        return { t.right() - 26, t.y + (t.height - 20) / 2, 20, 20 };
    }
    ui::Rect plus_rect() const { return { 8 + count_ * tab_width() + 2, (bounds().height - 28) / 2 + 2, 28, 28 }; }

    int hit(int x, int y) const {
        if (plus_rect().contains(x, y)) return kPlus;
        for (int i = 0; i < count_; ++i) {
            if (tab(i).contains(x, y)) return i;
        }
        return kNone;
    }

    void paint(ui::Canvas& canvas) override {
        const ui::Theme& t = ui::theme();
        canvas.fill({ 0, 0, bounds().width, bounds().height }, t.panel);
        canvas.fill({ 0, bounds().height - 1, bounds().width, 1 }, t.divider);
        for (int i = 0; i < count_; ++i) {
            const ui::Rect r = tab(i);
            const bool active = i == active_, hover = i == hover_;
            if (active) {
                canvas.fill_top_rounded(r, 8, t.window);
                canvas.fill({ r.x + 12, r.y, r.width - 24, 2 }, t.accent);
            } else if (hover) {
                canvas.fill_top_rounded(r, 8, t.subtle);
            }
            const bool close = active || hover;
            canvas.text({ r.x + 12, r.y, r.width - 12 - (close ? 30 : 12), r.height }, titles_[i],
                        active ? t.fontMedium() : t.font(), active ? t.text : t.textDim);
            if (close && close_.valid() && r.width > 60) {
                const ui::Rect c = close_rect(i);
                if (hover && overClose_) canvas.fill_rounded(c, 6, t.controlHover);
                canvas.image(close_, ui::Point { c.x + 4, c.y + 4 });
            }
        }
        const ui::Rect p = plus_rect();
        if (hover_ == kPlus) canvas.fill_rounded(p, 6, t.controlHover);
        if (plus_.valid()) canvas.image(plus_, ui::Point { p.x + 6, p.y + 6 });
    }

    void track(int x, int y) {
        const int at = hit(x, y);
        const bool close = at >= 0 && close_rect(at).contains(x, y);
        if (at != hover_ || close != overClose_) {
            hover_ = at;
            overClose_ = close;
            invalidate();
        }
    }
    void mouse_move(const ui::MouseEvent& m) override { track(m.x, m.y); }
    void mouse_leave() override {
        hover_ = kNone;
        overClose_ = false;
        invalidate();
    }
    void mouse_down(const ui::MouseEvent& m) override {
        const int at = hit(m.x, m.y);
        if (m.button == ui::MouseLeft) {
            if (at == kPlus) {
                delegate->new_tab();
            } else if (at >= 0 && close_rect(at).contains(m.x, m.y) && tab(at).width > 60) {
                delegate->close_tab(at);
            } else if (at >= 0) {
                delegate->select_tab(at);
            }
        } else if (m.button == ui::MouseMiddle && at >= 0) {
            delegate->close_tab(at);
        }
    }

private:
    char titles_[kMaxTabs][96] = {};
    int count_ = 0, active_ = 0, hover_ = kNone;
    bool overClose_ = false;
    ui::Image close_, plus_;
};

// ---- the page ------------------------------------------------------------------

class PageView : public ui::Control {
public:
    using ui::Control::Control;

    Chrome::Delegate* delegate = nullptr;

    void set_hover_text(const char* text) {
        char next[512];
        ascii(next, sizeof(next), text);
        if (std::strcmp(next, hoverText_) != 0) {
            invalidate(hover_rect());
            copy(hoverText_, sizeof(hoverText_), next);
            invalidate(hover_rect());
        }
    }

    // Keys that are the window's, not the page's.
    bool is_shortcut(const ui::KeyEvent& key) const;
    bool escapeLeavesFullscreen = false;   // a page holds fullscreen

protected:
    ui::Rect hover_rect() const {
        if (!hoverText_[0]) return {};
        const int width = ui::theme().fontSmall().width(hoverText_) + 24;
        const int room = bounds().width - 16;
        return { 8, bounds().height - 36, width < room ? width : room, 28 };
    }

    void paint(ui::Canvas& canvas) override {
        const Chrome::Frame frame = delegate->frame();
        int width = 0, height = 0;
        if (frame.pixels) {
            width = frame.width < bounds().width ? frame.width : bounds().width;
            height = frame.height < bounds().height ? frame.height : bounds().height;
            canvas.copy(frame.pixels, frame.pitch, { 0, 0, width, height }, { 0, 0 }, true);
        }
        const ui::Color rest = frame.pixels ? ui::theme().field : ui::theme().window;
        if (width < bounds().width) canvas.fill({ width, 0, bounds().width - width, bounds().height }, rest);
        if (height < bounds().height) canvas.fill({ 0, height, width, bounds().height - height }, rest);
        if (hoverText_[0]) {
            const ui::Rect r = hover_rect();
            canvas.fill_rounded(r, 8, ui::theme().tooltip);
            canvas.text({ r.x + 12, r.y, r.width - 24, r.height }, hoverText_, ui::theme().fontSmallMedium(), ui::theme().tooltipText);
        }
    }

    bool key_down(const ui::KeyEvent& key) override {
        if (is_shortcut(key)) return false;
        send_key(key, true);
        return true;
    }
    void mouse_down(const ui::MouseEvent& m) override { send(Chrome::MouseKind::Down, m, 0); }
    void mouse_up(const ui::MouseEvent& m) override { send(Chrome::MouseKind::Up, m, 0); }
    void mouse_move(const ui::MouseEvent& m) override {
        last_ = m;
        send(Chrome::MouseKind::Move, m, 0);
    }
    void mouse_leave() override { send(Chrome::MouseKind::Leave, last_, 0); }
    bool wheel(int delta) override {
        send(Chrome::MouseKind::Wheel, last_, delta);
        return true;
    }
    void focus_changed(bool focused) override { delegate->page_focus(focused && window()->focused()); }
    bool focusable() const override { return true; }
    void resized() override { delegate->page_resized(bounds().width, bounds().height); }

public:
    void send_key(const ui::KeyEvent& key, bool down) {
        Chrome::KeyInput input = {};
        input.key = key.key;
        input.down = down;
        input.repeat = key.repeat;
        input.shift = key.shift();
        input.ctrl = key.ctrl();
        input.alt = key.alt();
        std::memcpy(input.text, key.text, sizeof(input.text));
        delegate->key(input);
    }

private:
    void send(Chrome::MouseKind kind, const ui::MouseEvent& m, int wheel) {
        Chrome::MouseInput input = {};
        input.kind = kind;
        input.x = m.x;
        input.y = m.y;
        input.buttons = m.buttons;
        input.button = m.button;
        input.clicks = m.clicks;
        input.wheel = wheel;
        input.shift = window()->key_held(std::KeyLeftShift) || window()->key_held(std::KeyRightShift);
        input.ctrl = window()->key_held(std::KeyLeftControl) || window()->key_held(std::KeyRightControl);
        input.alt = window()->key_held(std::KeyLeftAlt) || window()->key_held(std::KeyRightAlt);
        delegate->mouse(input);
    }

    char hoverText_[512] = {};
    ui::MouseEvent last_ = {};
};

bool PageView::is_shortcut(const ui::KeyEvent& key) const {
    if (key.key == std::KeyF11 || (key.key == std::KeyEscape && escapeLeavesFullscreen && !key.ctrl() && !key.alt())) {
        return true;
    }
    if (key.alt()) {
        return key.key == std::KeyLeft || key.key == std::KeyRight || key.key == std::KeyD;
    }
    if (key.ctrl()) {
        switch (key.key) {
        case std::KeyT: case std::KeyW: case std::KeyL: case std::KeyR: case std::KeyF: case std::KeyTab:
        case std::KeyPageUp: case std::KeyPageDown: case std::KeyMinus: case std::KeyEqual: case std::Key0:
        case std::KeypadPlus: case std::KeypadMinus:
            return true;
        default:
            return false;
        }
    }
    return key.key == std::KeyF5 || key.key == std::KeyF6 || key.key == std::KeyF3;
}

// ---- a popup list: <select>, context menus -----------------------------------------

class Popup : public ui::Control {
public:
    using ui::Control::Control;

    ui::Callback<void(int)> on_choose;   // -1: dismissed

    void show(ui::Rect at, const char* const* items, const bool* enabled, int count, int selected) {
        count_ = count < kMax ? count : kMax;
        for (int i = 0; i < count_; ++i) {
            ascii(items_[i], sizeof(items_[i]), items[i]);
            enabled_[i] = !enabled || enabled[i];
        }
        hover_ = selected;
        top_ = 0;
        const ui::Rect room = parent()->bounds();
        int width = at.width;
        for (int i = 0; i < count_; ++i) {
            const int w = ui::theme().font().width(items_[i]) + 24;
            if (w > width) width = w;
        }
        if (width > room.width - 16) width = room.width - 16;
        int height = count_ * kRow + 8;
        if (height > room.height - 16) height = room.height - 16;
        rows_ = (height - 8) / kRow;
        int x = at.x, y = at.y;
        if (x + width > room.width - 8) x = room.width - 8 - width;
        if (y + height > room.height - 8) y = room.height - 8 - height;
        set_bounds({ x < 8 ? 8 : x, y < 8 ? 8 : y, width, height });
        if (hover_ >= rows_) top_ = hover_ - rows_ + 1;
        set_visible(true);
        focus();
        invalidate();
    }
    void dismiss() {
        if (visible()) choose(-1);
    }

protected:
    static constexpr int kRow = 30, kMax = 512;

    int row_at(int y) const {
        const int row = (y - 4) / kRow + top_;
        return y >= 4 && row < count_ && row < top_ + rows_ ? row : -1;
    }
    void paint(ui::Canvas& canvas) override {
        const ui::Theme& t = ui::theme();
        const ui::Rect all = { 0, 0, bounds().width, bounds().height };
        canvas.fill_rounded(all, 8, t.tooltip);
        canvas.frame(all, t.border, 1, 8);
        for (int i = top_; i < count_ && i < top_ + rows_; ++i) {
            const ui::Rect row = { 4, 4 + (i - top_) * kRow, all.width - 8, kRow };
            if (i == hover_ && enabled_[i]) canvas.fill_rounded(row, t.radius, t.selection);
            canvas.text({ row.x + 8, row.y, row.width - 16, row.height }, items_[i], t.font(),
                        enabled_[i] ? t.text : t.textDisabled);
        }
    }
    void mouse_move(const ui::MouseEvent& m) override {
        const int row = row_at(m.y);
        if (row >= 0 && row != hover_) {
            hover_ = row;
            invalidate();
        }
    }
    void mouse_up(const ui::MouseEvent& m) override {
        const int row = row_at(m.y);
        if (m.button == ui::MouseLeft && row >= 0 && enabled_[row]) choose(row);
    }
    bool wheel(int delta) override {
        top_ -= delta * 3;
        if (top_ > count_ - rows_) top_ = count_ - rows_;
        if (top_ < 0) top_ = 0;
        invalidate();
        return true;
    }
    bool key_down(const ui::KeyEvent& key) override {
        const auto move = [this](int by) {
            int at = hover_;
            do { at += by; } while (at >= 0 && at < count_ && !enabled_[at]);
            if (at < 0 || at >= count_) return;
            hover_ = at;
            if (hover_ < top_) top_ = hover_;
            if (hover_ >= top_ + rows_) top_ = hover_ - rows_ + 1;
            invalidate();
        };
        switch (key.key) {
        case std::KeyDown: move(1); return true;
        case std::KeyUp: move(-1); return true;
        case std::KeyEnter: case std::KeypadEnter: case std::KeySpace:
            if (hover_ >= 0 && enabled_[hover_]) choose(hover_);
            return true;
        case std::KeyEscape: choose(-1); return true;
        default: return true;
        }
    }
    void focus_changed(bool focused) override {
        if (!focused && visible()) choose(-1);
    }
    bool focusable() const override { return true; }

private:
    void choose(int row) {
        set_visible(false);
        if (on_choose) on_choose(row);
    }

    char items_[kMax][96] = {};
    bool enabled_[kMax] = {};
    int count_ = 0, rows_ = 0, top_ = 0, hover_ = -1;
};

// ---- the window ----------------------------------------------------------------

class Win : public ui::Window {
public:
    explicit Win(Chrome::Delegate& d) : delegate(d) {
        tabs.delegate = &d;
        page.delegate = &d;
    }

    Chrome::Delegate& delegate;
    TabStrip tabs { this };
    ui::Panel toolbar { this };
    ui::Button back { &toolbar }, forward { &toolbar }, reload { &toolbar };
    ui::TextBox url { &toolbar };
    PageView page { this };
    ui::Panel findBar { this };
    ui::TextBox findText { &findBar };
    ui::Label findCount { &findBar };
    ui::Button findPrevious { &findBar }, findNext { &findBar }, findClose { &findBar };
    Popup popup { &page };
    ui::MessageSheet sheet { this };

    bool loading = false, canBack = false, canForward = false, popupIsMenu = false;
    Chrome::Dialog dialog = Chrome::Dialog::Alert;

    ui::Image icon(const char* name, ui::Color color) {
        ui::Image image;
        char path[96];
        std::snprintf(path, sizeof(path), "/System/Assets/icons/%s.svg", name);
        image.load_svg(path, 16, 16);
        image.tint(color);
        return image;
    }

    void on_create() override {
        const ui::Theme& t = ui::theme();
        backIcon = icon("back", t.text);
        forwardIcon = icon("forward", t.text);
        reloadIcon = icon("reload", t.text);
        stopIcon = icon("close", t.text);
        backOff = icon("back", t.textDisabled);
        forwardOff = icon("forward", t.textDisabled);
        globe = icon("globe", t.textDim);
        lock = icon("lock", t.success);
        upIcon = icon("up", t.text);
        chevron = icon("chevron", t.text);
        tabs.load();

        const ui::Size size = client_size();
        tabs.set_bounds({ 0, 0, size.width, kTabHeight }).set_anchor(ui::AnchorLeft | ui::AnchorTop | ui::AnchorRight);
        toolbar.set_background(t.window);
        toolbar.set_bounds({ 0, kTabHeight, size.width, kToolbar }).set_anchor(ui::AnchorLeft | ui::AnchorTop | ui::AnchorRight);
        const int y = (kToolbar - 32) / 2;
        back.set_icon(&backIcon, &backOff).set_flat(true).set_bounds({ 8, y, 32, 32 });
        forward.set_icon(&forwardIcon, &forwardOff).set_flat(true).set_bounds({ 44, y, 32, 32 });
        reload.set_icon(&reloadIcon).set_flat(true).set_bounds({ 80, y, 32, 32 });
        url.set_placeholder("Search or enter an address").set_icon(&globe).set_select_on_focus(true);
        url.set_bounds({ 120, y, size.width - 128, 32 }).set_anchor(ui::AnchorLeft | ui::AnchorTop | ui::AnchorRight);
        const int top = kTabHeight + kToolbar + 1;
        page.set_bounds({ 0, top, size.width, size.height - top }).set_anchor(ui::AnchorAll);

        findBar.set_background(t.panel).set_border(true);
        findBar.set_bounds({ size.width - 388, top + 8, 372, 44 }).set_anchor(ui::AnchorTop | ui::AnchorRight);
        findText.set_placeholder("Find on this page").set_bounds({ 8, 6, 176, 32 });
        findCount.set_align(ui::AlignRight | ui::AlignMiddle).set_color(t.textDim).set_bounds({ 188, 6, 64, 32 });
        findPrevious.set_icon(&upIcon).set_flat(true).set_bounds({ 260, 6, 32, 32 });
        findNext.set_icon(&chevron).set_flat(true).set_bounds({ 296, 6, 32, 32 });
        findClose.set_icon(&stopIcon).set_flat(true).set_bounds({ 332, 6, 32, 32 });
        findBar.set_visible(false);
        popup.set_visible(false);

        back.on_click = [this] { delegate.back(); page.focus(); };
        forward.on_click = [this] { delegate.forward(); page.focus(); };
        reload.on_click = [this] {
            if (loading) delegate.stop(); else delegate.reload();
            page.focus();
        };
        url.on_enter = [this](const char* text) {
            char typed[ui::TextBox::kMaxLength + 1];
            copy(typed, sizeof(typed), text);
            page.focus();
            delegate.navigate(typed);
        };
        url.on_focus_change = [this](bool focused) {
            if (!focused) url.set_text(shownUrl);   // what was typed and not entered goes
        };
        findText.on_change = [this](const char* text) { delegate.find(text); };
        findText.on_enter = [this](const char*) { delegate.find_next(key_held(std::KeyLeftShift) || key_held(std::KeyRightShift)); };
        findPrevious.on_click = [this] { delegate.find_next(true); };
        findNext.on_click = [this] { delegate.find_next(false); };
        findClose.on_click = [this] { close_find(); };
        popup.on_choose = [this](int item) {
            page.focus();
            delegate.select_closed(item);
        };
        sheet.on_choice = [this](int choice) {
            page.focus();
            delegate.dialog_closed(dialog, choice == 0);
        };
        page.focus();
    }

    void on_paint(ui::Canvas& canvas, const ui::Rect& dirty) override {
        const ui::Theme& t = ui::theme();
        canvas.fill(dirty, t.window);
        const int y = kTabHeight + kToolbar;
        canvas.fill({ 0, y, client_size().width, 1 }, t.divider);
        if (loading) canvas.fill({ 0, y, client_size().width / 3, 1 }, t.accent);
    }

    bool on_key_down(const ui::KeyEvent& key) override {
        if (key.alt()) {
            switch (key.key) {
            case std::KeyLeft: delegate.back(); return true;
            case std::KeyRight: delegate.forward(); return true;
            case std::KeyD: url.focus(); return true;
            default: return false;
            }
        }
        if (key.ctrl()) {
            switch (key.key) {
            case std::KeyT: delegate.new_tab(); return true;
            case std::KeyW: delegate.close_tab(-1); return true;
            case std::KeyL: url.focus(); return true;
            case std::KeyR: delegate.reload(); return true;
            case std::KeyF: open_find(); return true;
            case std::KeyTab: delegate.select_tab(key.shift() ? -1 : -2); return true;
            case std::KeyPageUp: delegate.select_tab(-1); return true;
            case std::KeyPageDown: delegate.select_tab(-2); return true;
            case std::KeyMinus: case std::KeypadMinus: delegate.zoom(-1); return true;
            case std::KeyEqual: case std::KeypadPlus: delegate.zoom(1); return true;
            case std::Key0: delegate.zoom(0); return true;
            default: return false;
            }
        }
        switch (key.key) {
        case std::KeyF11:
            if (!key.repeat) {
                if (chromeHidden) delegate.leave_fullscreen(true); else delegate.user_fullscreen();
            }
            return true;
        case std::KeyF5: delegate.reload(); return true;
        case std::KeyF6: url.focus(); return true;
        case std::KeyF3: delegate.find_next(key.shift()); return true;
        case std::KeyEscape:
            if (page.escapeLeavesFullscreen && !findText.focused() && !url.focused()) {
                delegate.leave_fullscreen(false);
            } else if (findText.focused()) {
                close_find();
            } else if (url.focused()) {
                page.focus();
            }
            return true;
        default: return false;
        }
    }
    bool on_key_up(const ui::KeyEvent& key) override {
        if (page.focused()) page.send_key(key, false);
        return true;
    }
    void on_focus(bool focused) override { delegate.page_focus(focused && page.focused()); }
    bool on_close() override { return delegate.close_window(); }

    // The page alone over the whole screen, or the tab strip and toolbar back.
    void set_page_fullscreen(bool on, bool escapeLeaves) {
        page.escapeLeavesFullscreen = on && escapeLeaves;
        if (on != chromeHidden) {
            chromeHidden = on;
            const ui::Size size = client_size();
            tabs.set_visible(!on);
            toolbar.set_visible(!on);
            const int top = on ? 0 : kTabHeight + kToolbar + 1;
            page.set_bounds({ 0, top, size.width, size.height - top }).set_anchor(ui::AnchorAll);
            const int findTop = top + 8;
            findBar.set_bounds({ size.width - 388, findTop, 372, 44 }).set_anchor(ui::AnchorTop | ui::AnchorRight);
            invalidate();
        }
        set_fullscreen(on);
        page.focus();
    }

    void open_find() {
        findBar.set_visible(true);
        findText.focus();
        findText.select_all();
    }
    void close_find() {
        findBar.set_visible(false);
        page.focus();
        delegate.find_end();
    }

    static constexpr int kToolbar = 44;
    bool chromeHidden = false;
    char shownUrl[ui::TextBox::kMaxLength + 1] = {};
    ui::Image backIcon, forwardIcon, reloadIcon, stopIcon, backOff, forwardOff, globe, lock, upIcon, chevron;
};

class BrowserImpl final : public Chrome::Browser {
public:
    explicit BrowserImpl(Chrome::Delegate& d) : win_(d) {}

    bool open(int width, int height) override {
        ui::WindowOptions options;
        options.width = width;
        options.height = height;
        options.title = "Ladybird";
        return win_.start(options);
    }
    long event_handle() const override { return static_cast<long>(win_.event_handle()); }
    bool step() override { return win_.step(); }
    int wait_ms() const override {
        const std::uint64_t ms = win_.wait_ms();
        return ms == std::kPollForever ? -1 : ms > 60000 ? 60000 : static_cast<int>(ms);
    }
    void finish() override { win_.finish(); }

    void set_tabs(const char* const* titles, int count, int active) override { win_.tabs.set(titles, count, active); }
    void set_url(const char* url, bool secure) override {
        copy(win_.shownUrl, sizeof(win_.shownUrl), url);
        if (!win_.url.focused()) win_.url.set_text(url);
        win_.url.set_icon(secure ? &win_.lock : &win_.globe);
    }
    void set_state(bool loading, bool back, bool forward) override {
        win_.loading = loading;
        win_.reload.set_icon(loading ? &win_.stopIcon : &win_.reloadIcon);
        win_.back.set_enabled(back);
        win_.forward.set_enabled(forward);
        win_.invalidate({ 0, kTabHeight + Win::kToolbar, win_.client_size().width, 1 });
    }
    void set_window_title(const char* title) override {
        // Window titles hold 63 characters, and the taskbar knows the browser
        // by the end of its own.
        char text[64], clean[52];
        ascii(clean, sizeof(clean), title);
        std::snprintf(text, sizeof(text), clean[0] ? "%s - Ladybird" : "%sLadybird", clean);
        win_.set_title(text);
    }
    void set_hover(const char* text) override { win_.page.set_hover_text(text); }
    void set_find_result(int current, int total) override {
        char text[32] = "";
        if (total == 0) {
            copy(text, sizeof(text), "no match");
        } else if (total > 0) {
            std::snprintf(text, sizeof(text), "%d of %d", current, total);
        }
        win_.findCount.set_text(text);
    }
    void frame_changed(const Chrome::Rect& d) override { win_.page.invalidate({ d.x, d.y, d.width, d.height }); }
    void frame_changed() override { win_.page.invalidate(); }
    Chrome::Rect page_rect() const override {
        const ui::Rect r = win_.page.bounds();
        return { r.x, r.y, r.width, r.height };
    }
    void focus_page() override { win_.page.focus(); }
    void focus_url() override { win_.url.focus(); }
    void show_dialog(Chrome::Dialog kind, const char* title, const char* message) override {
        win_.dialog = kind;
        char clean[512];
        ascii(clean, sizeof(clean), message);
        switch (kind) {
        case Chrome::Dialog::Alert: win_.sheet.show(title, clean, "OK"); break;
        case Chrome::Dialog::Confirm: win_.sheet.show(title, clean, "OK", "Cancel"); break;
        case Chrome::Dialog::BeforeUnload: win_.sheet.show(title, clean, "Leave", "Stay"); break;
        }
    }
    void show_select(int x, int y, int width, const char* const* items, const bool* enabled, int count, int selected) override {
        win_.popup.show({ x, y, width, 0 }, items, enabled, count, selected);
    }
    void show_menu(int x, int y, const char* const* items, int count) override {
        win_.popup.show({ x, y, 160, 0 }, items, nullptr, count, -1);
    }
    void set_fullscreen(bool fullscreen, bool escape_leaves) override { win_.set_page_fullscreen(fullscreen, escape_leaves); }

private:
    mutable Win win_;
};

}

namespace Chrome {

Browser* Browser::create(Delegate& delegate) {
    return new BrowserImpl(delegate);
}

void set_clipboard(const char* text, size_t length) {
    ui::clipboard_set(text, length);
}

const char* clipboard() {
    return ui::clipboard_text();
}

}
