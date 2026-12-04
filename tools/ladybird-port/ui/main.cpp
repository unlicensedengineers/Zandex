// Ladybird's front end on InstantOS: the browser (WebView::Application and a
// ViewImplementation per tab) and the window (Chrome.h) in one process, on
// LibCore's event loop. With --headless it has no window at all.

#include "Chrome.h"

#include <AK/CharacterTypes.h>
#include <AK/NeverDestroyed.h>
#include <AK/StringBuilder.h>
#include <AK/Utf8View.h>
#include <LibCore/EventLoop.h>
#include <LibCore/File.h>
#include <LibCore/Notifier.h>
#include <LibCore/Promise.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibCore/Timer.h>
#include <LibFileSystem/FileSystem.h>
#include <LibGfx/SharedImageBuffer.h>
#include <LibGfx/SystemTheme.h>
#include <LibMain/Main.h>
#include <LibURL/URL.h>
#include <LibWebCommon/WebView/Utilities.h>
#include <LibWebView/Application.h>
#include <LibWebView/ContextMenuRequest.h>
#include <LibWebView/URL.h>
#include <LibWebView/Utilities.h>
#include <LibWebView/ViewImplementation.h>

#include <stdlib.h>
#include <unistd.h>

#include <instantos/clipboard.h>

extern "C" int instantos_handle_fd(long handle);

namespace InstantOS {

class Tab;

class Application final : public WebView::Application {
    WEB_VIEW_APPLICATION(Application)

public:
    Application() = default;

    virtual Optional<WebView::ViewImplementation&> active_web_view() const override;
    virtual Optional<WebView::ViewImplementation&> open_blank_new_tab(Web::HTML::ActivateTab, WebView::ViewImplementation const* = nullptr) const override;

    virtual Utf16String clipboard_text(ClipboardType = ClipboardType::Text) const override;
    virtual void set_clipboard_text(String, ClipboardType = ClipboardType::Text) override;
    virtual Web::Clipboard::SystemClipboardItem clipboard_item() const override;
    virtual void insert_clipboard_item(Web::Clipboard::SystemClipboardItem) override;

    virtual bool platform_reports_scroll_momentum() const override { return false; }

protected:
    virtual void create_platform_options(WebView::BrowserOptions&, WebView::RequestServerOptions&, WebView::WebContentOptions&) override { }
    // One browser per profile is not enforced: a second window is a second browser.
    virtual bool should_coordinate_browser_process() const override { return false; }
    virtual NonnullRefPtr<Core::Promise<ByteString>> ask_user_for_download_path(ByteString const& file) const override;

};

class Window;

class Tab final : public WebView::ViewImplementation {
public:
    AK_ALLOC_WITH_KMALLOC;

    static NonnullOwnPtr<Tab> create(Window&, Optional<WebView::CanonicalTraversable&> = {});

    void set_size(int width, int height)
    {
        m_size = { width, height };
        set_window_size({ width, height });
        handle_resize();
    }
    void set_shown(bool shown)
    {
        set_current_tab_of_window(shown);
        set_system_visibility_state(shown ? Web::HTML::VisibilityState::Visible : Web::HTML::VisibilityState::Hidden);
    }
    ByteString tab_title() const
    {
        auto text = title().to_utf8().to_byte_string();
        if (!text.is_empty())
            return text;
        auto url = displayed_url().serialize().to_byte_string();
        return url.is_empty() || url == "about:blank"sv ? ByteString { "New tab" } : url;
    }
    Optional<Gfx::IntRect> take_damage() { return AK::exchange(m_damage, {}); }

    bool loading { false };
    ByteString hover;

private:
    Tab(Window&, Core::AnonymousBuffer theme);

    virtual Web::DevicePixelSize viewport_size() const override { return m_size; }
    virtual Gfx::IntPoint to_content_position(Gfx::IntPoint p) const override { return p; }
    virtual Gfx::IntPoint to_widget_position(Gfx::IntPoint p) const override { return p; }
    virtual Core::AnonymousBuffer system_theme() override { return m_theme; }
    virtual Optional<ScreenRects> screen_rects() const override
    {
        Web::DevicePixelRect screen { 0, 0, 1920, 1080 };
        return ScreenRects { .rects = { screen }, .available_rects = { screen }, .main_screen_index = 0 };
    }
    virtual void update_zoom() override { ViewImplementation::update_zoom(); }
    virtual void did_accept_presented_backing_store(i32, Gfx::IntRect damage) override
    {
        m_damage = m_damage.has_value() ? m_damage->united(damage) : damage;
    }
    virtual void did_request_context_menu(WebView::ContextMenuRequest) override;
    virtual void did_change_state() override;

    Window& m_window;
    Core::AnonymousBuffer m_theme;
    Web::DevicePixelSize m_size { 800, 600 };
    Optional<Gfx::IntRect> m_damage;
};

class Window final : public Chrome::Delegate {
public:
    AK_ALLOC_WITH_KMALLOC;

    static Window* the() { return s_the; }

    Window() { s_the = this; }
    virtual ~Window() override { s_the = nullptr; }

    bool open(Core::EventLoop& loop)
    {
        m_loop = &loop;
        m_chrome = Chrome::Browser::create(*this);
        if (!m_chrome->open(1100, 720))
            return false;
        auto fd = instantos_handle_fd(m_chrome->event_handle());
        if (fd < 0)
            return false;
        m_notifier = Core::Notifier::construct(fd, Core::Notifier::Type::Read);
        m_notifier->on_activation = [this] { step(); };
        m_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(1), [this] { step(); });
        schedule_step();
        return true;
    }

    Tab& add_tab(NonnullOwnPtr<Tab> tab, bool activate)
    {
        m_tabs.append(move(tab));
        if (activate || m_tabs.size() == 1)
            activate_tab(m_tabs.size() - 1);
        else
            tabs_changed();
        return *m_tabs.last();
    }

    Tab* active() { return m_tabs.is_empty() ? nullptr : m_tabs[m_active].ptr(); }
    bool is_active(Tab const& tab) { return active() == &tab; }
    Chrome::Browser& chrome() { return *m_chrome; }

    void activate_tab(size_t index)
    {
        if (auto* old = active(); old && index != m_active) {
            if (m_fullscreen_tab == old) {
                end_page_fullscreen(true);
                m_chrome->set_fullscreen(m_user_fullscreen, false);
            }
            old->set_shown(false);
        }
        m_active = index;
        auto& tab = *m_tabs[index];
        auto rect = m_chrome->page_rect();
        tab.set_size(rect.width, rect.height);
        tab.set_shown(true);
        tab.set_has_system_focus(m_page_focused);
        tabs_changed();
        tab_state_changed(tab);
        url_changed(tab);
        m_chrome->set_hover(tab.hover.characters());
        m_chrome->frame_changed();
        schedule_step();
    }

    void remove_tab(Tab& tab)
    {
        auto index = m_tabs.find_first_index_if([&](auto& t) { return t.ptr() == &tab; });
        if (!index.has_value())
            return;
        if (m_fullscreen_tab == &tab) {
            m_fullscreen_tab = nullptr;
            m_chrome->set_fullscreen(m_user_fullscreen, false);
        }
        // NB: The view is being called from; it goes once that has returned.
        auto gone = m_tabs.take(*index);
        Core::deferred_invoke([gone = move(gone)] { });
        if (m_tabs.is_empty()) {
            m_active = 0;
            m_loop->quit(0);
            return;
        }
        if (m_active >= m_tabs.size() || *index < m_active)
            m_active = m_active > 0 ? m_active - 1 : 0;
        activate_tab(m_active);
    }

    // A page asked for fullscreen (the fullscreen API: a video's button). Only
    // the tab on display gets it; the page hears that it has it at once and is
    // resized when the compositor has made the window cover the screen.
    void enter_page_fullscreen(Tab& tab)
    {
        if (!is_active(tab)) {
            tab.deny_fullscreen_window();
            return;
        }
        if (m_fullscreen_tab && m_fullscreen_tab != &tab)
            end_page_fullscreen(true);
        m_fullscreen_tab = &tab;
        m_chrome->set_fullscreen(true, true);
        tab.set_is_fullscreen(Web::ViewportIsFullscreen::Yes);
    }
    // The page left it by itself (document.exitFullscreen, or Escape handled there).
    void exit_page_fullscreen(Tab& tab)
    {
        if (m_fullscreen_tab != &tab)
            return;
        m_fullscreen_tab = nullptr;
        tab.set_is_fullscreen(Web::ViewportIsFullscreen::No);
        m_chrome->set_fullscreen(m_user_fullscreen, false);
    }
    // The window ends the page's fullscreen (Escape, F11, another tab): the
    // page is told to leave it.
    void end_page_fullscreen(bool tell_page)
    {
        auto* tab = AK::exchange(m_fullscreen_tab, nullptr);
        if (!tab)
            return;
        if (tell_page)
            tab->exit_fullscreen();
        tab->set_is_fullscreen(Web::ViewportIsFullscreen::No);
    }

    void tabs_changed()
    {
        Vector<ByteString> titles;
        Vector<char const*> pointers;
        for (auto& tab : m_tabs)
            titles.append(tab->tab_title());
        for (auto& title : titles)
            pointers.append(title.characters());
        m_chrome->set_tabs(pointers.data(), static_cast<int>(pointers.size()), static_cast<int>(m_active));
        if (auto* tab = active())
            m_chrome->set_window_title(tab->tab_title().characters());
        schedule_step();
    }

    void url_changed(Tab& tab)
    {
        if (!is_active(tab))
            return;
        auto const& url = tab.displayed_url();
        auto text = url == URL::about_blank() || url == new_tab_url() ? ByteString {} : url.serialize().to_byte_string();
        m_chrome->set_url(text.characters(), url.scheme() == "https"sv);
        schedule_step();
    }

    void tab_state_changed(Tab& tab)
    {
        if (!is_active(tab))
            return;
        auto has_history = [&](int direction) {
            return tab.has_traversable() && !tab.session_history_traversal_items(direction).is_empty();
        };
        m_chrome->set_state(tab.loading, has_history(-1), has_history(1));
        schedule_step();
    }

    void hover_changed(Tab& tab)
    {
        if (is_active(tab)) {
            m_chrome->set_hover(tab.hover.characters());
            schedule_step();
        }
    }

    void frame_ready(Tab& tab)
    {
        auto damage = tab.take_damage();
        if (!is_active(tab))
            return;
        if (damage.has_value() && !damage->is_empty())
            m_chrome->frame_changed({ damage->x(), damage->y(), damage->width(), damage->height() });
        else
            m_chrome->frame_changed();
        schedule_step();
    }

    void show_dialog(Tab& tab, Chrome::Dialog kind, ByteString const& message)
    {
        if (!is_active(tab)) {
            if (auto index = m_tabs.find_first_index_if([&](auto& t) { return t.ptr() == &tab; }); index.has_value())
                activate_tab(*index);
        }
        auto site = tab.url().host().has_value() ? ByteString::formatted("{} says", tab.url().serialized_host()) : ByteString { "The page says" };
        m_chrome->show_dialog(kind, site.characters(), message.characters());
        schedule_step();
    }

    void show_select(Gfx::IntPoint at, int width, Vector<Web::HTML::SelectItem> const& items)
    {
        m_popup_ids.clear();
        Vector<ByteString> labels;
        Vector<bool> enabled;   // (AK's holds plain bools)
        int selected = -1;
        auto add_option = [&](Web::HTML::SelectItemOption const& option, bool indent) {
            if (option.selected)
                selected = static_cast<int>(labels.size());
            labels.append(ByteString::formatted("{}{}", indent ? "    "sv : ""sv, option.label.to_utf8()));
            enabled.append(!option.disabled);
            m_popup_ids.append(option.id);
        };
        for (auto const& item : items) {
            item.visit(
                [&](Web::HTML::SelectItemOption const& option) { add_option(option, false); },
                [&](Web::HTML::SelectItemOptionGroup const& group) {
                    labels.append(group.label.to_utf8().to_byte_string());
                    enabled.append(false);
                    m_popup_ids.append(0);
                    for (auto const& option : group.items)
                        add_option(option, true);
                },
                [&](Web::HTML::SelectItemSeparator const&) {});
        }
        Vector<char const*> pointers;
        for (auto& label : labels)
            pointers.append(label.characters());
        m_popup_is_menu = false;
        m_chrome->show_select(at.x(), at.y(), width, pointers.data(), enabled.data(), static_cast<int>(pointers.size()), selected);
        schedule_step();
    }

    struct MenuItem {
        char const* text;
        Function<void()> action;
    };
    void show_menu(Gfx::IntPoint at, Vector<MenuItem> items)
    {
        m_menu = move(items);
        Vector<char const*> pointers;
        for (auto& item : m_menu)
            pointers.append(item.text);
        m_popup_is_menu = true;
        m_chrome->show_menu(at.x(), at.y(), pointers.data(), static_cast<int>(pointers.size()));
        schedule_step();
    }

    // What was changed is drawn, and the timers (the caret's blink) run, when the loop gets to it.
    void schedule_step()
    {
        if (m_step_scheduled)
            return;
        m_step_scheduled = true;
        Core::deferred_invoke([] {
            if (auto* window = Window::the())
                window->step();
        });
    }

    void finish()
    {
        m_notifier = nullptr;
        m_timer = nullptr;
        m_tabs.clear();
        m_chrome->finish();
    }

    Function<void(bool)> before_unload_answer;

    // ^Chrome::Delegate
    virtual void navigate(char const* text) override
    {
        auto* tab = active();
        if (!tab)
            return;
        auto url = WebView::sanitize_url(StringView { text, __builtin_strlen(text) }, WebView::Application::settings().search_engine_settings().engine);
        if (url.has_value())
            tab->load_from_browser_ui(*url);
    }
    virtual void back() override { traverse(-1); }
    virtual void forward() override { traverse(1); }
    virtual void reload() override
    {
        if (auto* tab = active())
            tab->reload();
    }
    virtual void stop() override
    {
        if (auto* tab = active())
            tab->stop_loading();
    }
    virtual void zoom(int direction) override
    {
        auto* tab = active();
        if (!tab)
            return;
        if (direction > 0)
            tab->zoom_in();
        else if (direction < 0)
            tab->zoom_out();
        else
            tab->reset_zoom();
    }
    virtual void new_tab() override
    {
        auto& tab = add_tab(Tab::create(*this), true);
        tab.load_from_browser_ui(new_tab_url());
        m_chrome->focus_url();
        schedule_step();
    }
    virtual void close_tab(int index) override
    {
        auto at = index < 0 ? m_active : static_cast<size_t>(index);
        if (at < m_tabs.size())
            m_tabs[at]->request_close();
    }
    virtual void select_tab(int index) override
    {
        if (m_tabs.is_empty())
            return;
        auto count = m_tabs.size();
        size_t next = index == -1 ? (m_active + count - 1) % count : index == -2 ? (m_active + 1) % count : static_cast<size_t>(index);
        if (next < count && next != m_active)
            activate_tab(next);
        m_chrome->focus_page();
    }
    virtual void find(char const* text) override
    {
        auto* tab = active();
        if (!tab)
            return;
        if (!*text) {
            tab->find_in_page_end();
            m_chrome->set_find_result(0, -1);
            return;
        }
        tab->find_in_page(Utf16String::from_utf8_with_replacement_character(StringView { text, __builtin_strlen(text) }), CaseSensitivity::CaseInsensitive, true);
    }
    virtual void find_next(bool backwards) override
    {
        if (auto* tab = active()) {
            if (backwards)
                tab->find_in_page_previous_match();
            else
                tab->find_in_page_next_match();
        }
    }
    virtual void find_end() override
    {
        if (auto* tab = active())
            tab->find_in_page_end();
        m_chrome->set_find_result(0, -1);
    }
    virtual void key(Chrome::KeyInput const&) override;
    virtual void mouse(Chrome::MouseInput const&) override;
    virtual void page_focus(bool focused) override
    {
        m_page_focused = focused;
        if (auto* tab = active(); tab && tab->has_traversable())
            tab->set_has_system_focus(focused);
    }
    virtual void page_resized(int width, int height) override
    {
        if (auto* tab = active())
            tab->set_size(width, height);
    }
    virtual Chrome::Frame frame() override
    {
        auto* tab = active();
        if (!tab)
            return {};
        auto frame = tab->backing_stores().displayed_frame();
        if (frame.has_value() && !frame->shared_image_buffer) {
            // A GPU image (a dma-buf, with USE_VULKAN_DMABUF_IMAGES): this
            // window takes bitmaps, so the Compositor is told to share those
            // (it reads its GPU frames back into them) and reallocates.
            WebView::Application::the().notify_compositor_gpu_presentation_unavailable();
            return {};
        }
        if (!frame.has_value())
            return {};
        auto bitmap = frame->shared_image_buffer->bitmap_if_present();
        if (!bitmap)
            return {};
        return {
            .pixels = reinterpret_cast<u32 const*>(bitmap->scanline_u8(0)),
            .pitch = static_cast<int>(bitmap->pitch() / sizeof(u32)),
            .width = min(bitmap->width(), frame->size.width()),
            .height = min(bitmap->height(), frame->size.height()),
        };
    }
    virtual void user_fullscreen() override
    {
        m_user_fullscreen = true;
        m_chrome->set_fullscreen(true, m_fullscreen_tab != nullptr);
    }
    virtual void leave_fullscreen(bool all) override
    {
        end_page_fullscreen(true);
        if (all)
            m_user_fullscreen = false;
        m_chrome->set_fullscreen(m_user_fullscreen, false);
    }
    virtual void dialog_closed(Chrome::Dialog kind, bool accepted) override
    {
        if (kind == Chrome::Dialog::BeforeUnload) {
            if (before_unload_answer)
                AK::exchange(before_unload_answer, {})(accepted);
            return;
        }
        auto* tab = active();
        if (!tab)
            return;
        if (kind == Chrome::Dialog::Alert)
            tab->alert_closed();
        else
            tab->confirm_closed(accepted);
    }
    virtual void select_closed(int item) override
    {
        if (m_popup_is_menu) {
            auto items = move(m_menu);
            if (item >= 0 && static_cast<size_t>(item) < items.size())
                items[item].action();
            return;
        }
        auto* tab = active();
        if (!tab)
            return;
        if (item >= 0 && static_cast<size_t>(item) < m_popup_ids.size())
            tab->select_dropdown_closed(m_popup_ids[item]);
        else
            tab->select_dropdown_closed({});
    }
    virtual bool close_window() override { return true; }

private:
    void traverse(int delta)
    {
        if (auto* tab = active())
            tab->traverse_the_history_by_delta(delta);
    }

    static URL::URL new_tab_url() { return WebView::Application::settings().new_tab_page_url(); }

    void step()
    {
        m_step_scheduled = false;
        if (!m_chrome->step()) {
            m_loop->quit(0);
            return;
        }
        auto wait = m_chrome->wait_ms();
        if (wait == 0)
            schedule_step();
        else if (wait > 0)
            m_timer->restart(AK::Duration::from_milliseconds(wait));
    }

    inline static Window* s_the { nullptr };
    Core::EventLoop* m_loop { nullptr };
    Chrome::Browser* m_chrome { nullptr };
    RefPtr<Core::Notifier> m_notifier;
    RefPtr<Core::Timer> m_timer;
    Vector<NonnullOwnPtr<Tab>> m_tabs;
    size_t m_active { 0 };
    bool m_step_scheduled { false };
    bool m_page_focused { true };
    Tab* m_fullscreen_tab { nullptr };   // the tab whose page holds fullscreen
    bool m_user_fullscreen { false };    // F11
    bool m_popup_is_menu { false };
    Vector<u32> m_popup_ids;
    Vector<MenuItem> m_menu;
};

// ---- input -------------------------------------------------------------------

using Web::UIEvents::KeyCode;

static Web::UIEvents::KeyModifier modifiers_of(bool shift, bool ctrl, bool alt)
{
    auto modifiers = Web::UIEvents::Mod_None;
    if (shift)
        modifiers |= Web::UIEvents::Mod_Shift;
    if (ctrl)
        modifiers |= Web::UIEvents::Mod_Ctrl;
    if (alt)
        modifiers |= Web::UIEvents::Mod_Alt;
    return modifiers;
}

// USB HID usages (the system's key codes) of the keys that type nothing, and
// of letters and digits pressed with Ctrl or Alt.
static KeyCode key_code_of(u16 usage)
{
    if (usage >= 0x04 && usage <= 0x1D)
        return Web::UIEvents::code_point_to_key_code('A' + (usage - 0x04));
    if (usage >= 0x1E && usage <= 0x26)
        return Web::UIEvents::code_point_to_key_code('1' + (usage - 0x1E));
    if (usage >= 0x3A && usage <= 0x45)
        return static_cast<KeyCode>(to_underlying(KeyCode::Key_F1) + (usage - 0x3A));
    if (usage >= 0x59 && usage <= 0x61)
        return Web::UIEvents::code_point_to_key_code('1' + (usage - 0x59));
    switch (usage) {
    case 0x27: case 0x62: return KeyCode::Key_0;
    case 0x28: case 0x58: return KeyCode::Key_Return;
    case 0x29: return KeyCode::Key_Escape;
    case 0x2A: return KeyCode::Key_Backspace;
    case 0x2B: return KeyCode::Key_Tab;
    case 0x2C: return KeyCode::Key_Space;
    case 0x2D: case 0x56: return KeyCode::Key_Minus;
    case 0x2E: return KeyCode::Key_Equal;
    case 0x2F: return KeyCode::Key_LeftBracket;
    case 0x30: return KeyCode::Key_RightBracket;
    case 0x31: return KeyCode::Key_Backslash;
    case 0x33: return KeyCode::Key_Semicolon;
    case 0x34: return KeyCode::Key_Apostrophe;
    case 0x35: return KeyCode::Key_Backtick;
    case 0x36: return KeyCode::Key_Comma;
    case 0x37: case 0x63: return KeyCode::Key_Period;
    case 0x38: case 0x54: return KeyCode::Key_Slash;
    case 0x39: return KeyCode::Key_CapsLock;
    case 0x46: return KeyCode::Key_PrintScreen;
    case 0x48: return KeyCode::Key_PauseBreak;
    case 0x49: return KeyCode::Key_Insert;
    case 0x4A: return KeyCode::Key_Home;
    case 0x4B: return KeyCode::Key_PageUp;
    case 0x4C: return KeyCode::Key_Delete;
    case 0x4D: return KeyCode::Key_End;
    case 0x4E: return KeyCode::Key_PageDown;
    case 0x4F: return KeyCode::Key_Right;
    case 0x50: return KeyCode::Key_Left;
    case 0x51: return KeyCode::Key_Down;
    case 0x52: return KeyCode::Key_Up;
    case 0x55: return KeyCode::Key_Asterisk;
    case 0x57: return KeyCode::Key_Plus;
    case 0xE0: return KeyCode::Key_LeftControl;
    case 0xE1: return KeyCode::Key_LeftShift;
    case 0xE2: return KeyCode::Key_LeftAlt;
    case 0xE4: return KeyCode::Key_RightControl;
    case 0xE5: return KeyCode::Key_RightShift;
    case 0xE6: return KeyCode::Key_RightAlt;
    default: return KeyCode::Key_Invalid;
    }
}

void Window::key(Chrome::KeyInput const& input)
{
    auto* tab = active();
    if (!tab)
        return;
    auto modifiers = modifiers_of(input.shift, input.ctrl, input.alt);
    u32 code_point = 0;
    if (auto text = StringView { input.text, __builtin_strlen(input.text) }; !text.is_empty()) {
        Utf8View view { text };
        if (view.validate())
            code_point = *view.begin();
    }
    auto key = key_code_of(input.key);
    if (code_point != 0 && !input.ctrl) {
        if (auto typed = Web::UIEvents::code_point_to_key_code(code_point); typed != KeyCode::Key_Invalid)
            key = typed;
    }
    if (input.key >= 0x54 && input.key <= 0x63)
        modifiers |= Web::UIEvents::Mod_Keypad;
    switch (key) {
    case KeyCode::Key_Return: code_point = '\n'; break;
    case KeyCode::Key_Tab: code_point = '\t'; break;
    case KeyCode::Key_Backspace: code_point = '\b'; break;
    default: break;
    }
    if (key == KeyCode::Key_Invalid && code_point == 0)
        return;
    // NB: Ctrl and Alt make a command of the key rather than text.
    bool inserts = input.down && code_point != 0 && !input.ctrl && !input.alt;
    tab->enqueue_input_event(Web::KeyEvent {
        input.down ? Web::KeyEvent::Type::KeyDown : Web::KeyEvent::Type::KeyUp,
        key, modifiers, code_point, input.repeat, inserts });
}

void Window::mouse(Chrome::MouseInput const& input)
{
    auto* tab = active();
    if (!tab)
        return;
    auto type = Web::MouseEvent::Type::MouseMove;
    double wheel_y = 0, ticks_y = 0;
    switch (input.kind) {
    case Chrome::MouseKind::Move: type = Web::MouseEvent::Type::MouseMove; break;
    case Chrome::MouseKind::Down: type = Web::MouseEvent::Type::MouseDown; break;
    case Chrome::MouseKind::Up: type = Web::MouseEvent::Type::MouseUp; break;
    case Chrome::MouseKind::Leave: type = Web::MouseEvent::Type::MouseLeave; break;
    case Chrome::MouseKind::Wheel:
        type = Web::MouseEvent::Type::MouseWheel;
        wheel_y = -input.wheel * 120.0;
        ticks_y = -input.wheel * 120.0;
        if (input.ctrl) {
            zoom(input.wheel);
            return;
        }
        break;
    }
    Web::DevicePixelPoint position { input.x, input.y };
    tab->enqueue_input_event(Web::MouseEvent {
        type, position, position,
        static_cast<Web::UIEvents::MouseButton>(input.kind == Chrome::MouseKind::Down || input.kind == Chrome::MouseKind::Up ? input.button : 0),
        static_cast<Web::UIEvents::MouseButton>(input.buttons),
        modifiers_of(input.shift, input.ctrl, input.alt),
        input.shift ? wheel_y : 0, input.shift ? 0 : wheel_y, input.shift ? ticks_y : 0, input.shift ? 0 : ticks_y,
        Web::WheelDeltaPrecision::Discrete, Web::ScrollGesturePhase::None, input.clicks, nullptr });
}

// ---- tabs ----------------------------------------------------------------------

NonnullOwnPtr<Tab> Tab::create(Window& window, Optional<WebView::CanonicalTraversable&> traversable)
{
    static NeverDestroyed<Core::AnonymousBuffer> theme { MUST(Gfx::load_system_theme(LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv).string())) };
    auto tab = adopt_own(*new Tab(window, theme.get()));
    tab->initialize_tab(Web::HTML::VisibilityState::Hidden, traversable);
    // Frames are copied out of shared bitmaps (Window::frame_ready); a GPU-painted one is read back into its bitmap by
    // the Compositor. Taking dma-buf images instead is plans/ladybird-gpu.md step 3.
    tab->set_presents_from_cpu_memory(true);
    return tab;
}

static void copy_text(ByteString const& text)
{
    if (!text.is_empty())
        Application::the().set_clipboard_text(MUST(String::from_byte_string(text)));
}

Tab::Tab(Window& window, Core::AnonymousBuffer theme)
    : ViewImplementation(WebView::IsPrivate::No)
    , m_window(window)
    , m_theme(move(theme))
{
    auto rect = window.chrome().page_rect();
    m_size = { rect.width, rect.height };

    on_ready_to_paint = [this] { m_window.frame_ready(*this); };
    on_title_change = [this](auto const&) { m_window.tabs_changed(); };
    on_url_change = [this](auto const&) {
        m_window.url_changed(*this);
        m_window.tab_state_changed(*this);
        m_window.tabs_changed();
    };
    on_loading_state_change = [this](bool is_loading) {
        loading = is_loading;
        m_window.tab_state_changed(*this);
    };
    on_link_hover = [this](auto const& url) {
        hover = url.serialize().to_byte_string();
        m_window.hover_changed(*this);
    };
    on_link_unhover = [this] {
        hover = {};
        m_window.hover_changed(*this);
    };
    on_new_web_view = [this](auto activate, auto, WebView::CanonicalTraversable& traversable) {
        auto& tab = m_window.add_tab(Tab::create(m_window, traversable), activate == Web::HTML::ActivateTab::Yes);
        return tab.handle();
    };
    on_activate_tab = [this] { m_window.chrome().focus_page(); };
    on_close = [this] { m_window.remove_tab(*this); };
    on_fullscreen_window = [this] { m_window.enter_page_fullscreen(*this); };
    on_exit_fullscreen_window = [this] { m_window.exit_page_fullscreen(*this); };
    on_request_alert = [this](auto const& message) { m_window.show_dialog(*this, Chrome::Dialog::Alert, message.to_utf8().to_byte_string()); };
    on_request_confirm = [this](auto const& message) { m_window.show_dialog(*this, Chrome::Dialog::Confirm, message.to_utf8().to_byte_string()); };
    // FIXME: Ask for the text: the answer is the default for now.
    on_request_prompt = [this](auto const&, auto const& default_text) { prompt_closed(default_text); };
    on_request_before_unload = [this](auto const&, auto on_complete) {
        m_window.before_unload_answer = move(on_complete);
        m_window.show_dialog(*this, Chrome::Dialog::BeforeUnload, "Leave this page? Changes you made may not be saved."sv);
    };
    on_request_color_picker = [this](auto) { color_picker_update({}, Web::HTML::ColorPickerUpdateState::Closed); };
    on_request_date_picker = [this](auto const&, auto const&, auto const&, auto const&) { date_picker_closed({}); };
    on_request_file_picker = [this](auto const&, auto) { file_picker_closed({}); };
    on_request_select_dropdown = [this](Gfx::IntPoint at, i32 minimum_width, Vector<Web::HTML::SelectItem> items) {
        m_window.show_select(at, minimum_width, items);
    };
    on_request_permission = [](auto const&, auto answer) { answer(Web::Permissions::PromptOutcome::Dismissed); };
    on_find_in_page = [this](size_t current, Optional<size_t> const& total) {
        m_window.chrome().set_find_result(static_cast<int>(current) + 1, total.has_value() ? static_cast<int>(*total) : 0);
        m_window.schedule_step();
    };
    // The editing commands a page left to the browser.
    on_finish_handling_key_event = [this](Web::KeyEvent const& event) {
        if (event.type != Web::KeyEvent::Type::KeyDown || (event.modifiers & Web::UIEvents::Mod_Ctrl) == 0)
            return;
        switch (event.key) {
        case KeyCode::Key_C: selected_text()->when_resolved([](auto const& text) { copy_text(text); }); break;
        case KeyCode::Key_X: cut_selected_text()->when_resolved([](auto const& text) { copy_text(text); }); break;
        case KeyCode::Key_V: paste_from_clipboard(Web::Clipboard::PasteMode::AllMimeTypes); break;
        case KeyCode::Key_A: select_all(); break;
        case KeyCode::Key_Z: (event.modifiers & Web::UIEvents::Mod_Shift) ? redo() : undo(); break;
        case KeyCode::Key_Y: redo(); break;
        default: break;
        }
    };
}

void Tab::did_change_state()
{
    m_window.tab_state_changed(*this);
}

void Tab::did_request_context_menu(WebView::ContextMenuRequest request)
{
    Vector<Window::MenuItem> items;
    if (request.link_navigation.has_value()) {
        auto url = request.link_navigation->url;
        items.append({ "Open link in new tab", [this, url] {
                          auto& tab = m_window.add_tab(Tab::create(m_window), false);
                          tab.load_from_browser_ui(url);
                      } });
        items.append({ "Copy link address", [url] { copy_text(url.serialize().to_byte_string()); } });
    }
    if (request.selected_text.has_value() && !request.selected_text->is_empty())
        items.append({ "Copy", [this] { selected_text()->when_resolved([](auto const& text) { copy_text(text); }); } });
    if (request.is_editable) {
        items.append({ "Cut", [this] { cut_selected_text()->when_resolved([](auto const& text) { copy_text(text); }); } });
        items.append({ "Paste", [this] { paste_from_clipboard(Web::Clipboard::PasteMode::AllMimeTypes); } });
        items.append({ "Select all", [this] { select_all(); } });
    }
    if (items.is_empty()) {
        items.append({ "Back", [this] { traverse_the_history_by_delta(-1); } });
        items.append({ "Forward", [this] { traverse_the_history_by_delta(1); } });
        items.append({ "Reload", [this] { reload(); } });
        items.append({ "View source", [this] { get_source(); } });
    }
    m_window.show_menu(request.widget_position, move(items));
}

// ---- the application -------------------------------------------------------------

Optional<WebView::ViewImplementation&> Application::active_web_view() const
{
    if (auto* window = Window::the(); window && window->active())
        return *window->active();
    return {};
}

Optional<WebView::ViewImplementation&> Application::open_blank_new_tab(Web::HTML::ActivateTab activate, WebView::ViewImplementation const*) const
{
    auto* window = Window::the();
    if (!window)
        return {};
    return window->add_tab(Tab::create(*window), activate == Web::HTML::ActivateTab::Yes);
}

// The system's clipboard (<instantos/clipboard.h>): every representation of
// the top entry, so a page pastes what any program copied, a screenshot
// (image/png) included, which a page receives as a file named image.png.
Web::Clipboard::SystemClipboardItem Application::clipboard_item() const
{
    Web::Clipboard::SystemClipboardItem item;
    ic_entry entries[1];
    if (ic_list(entries, 1) < 1)
        return item;
    auto const& entry = entries[0];
    for (u32 i = 0; i < entry.format_count && i < IC_MAX_FORMATS; ++i) {
        auto size = ic_get(entry.id, entry.mimes[i], nullptr, 0);
        if (size < 0)
            continue;
        auto buffer = ByteBuffer::create_uninitialized(static_cast<size_t>(size));
        if (buffer.is_error())
            continue;
        if (ic_get(entry.id, entry.mimes[i], buffer.value().data(), static_cast<u64>(size)) != size)
            continue;
        auto name = String::from_utf8(StringView { entry.mimes[i], __builtin_strlen(entry.mimes[i]) });
        if (name.is_error())
            continue;
        item.system_clipboard_representations.append({ .name = name.release_value(), .data = ByteString { buffer.value().bytes() } });
    }
    return item;
}

Utf16String Application::clipboard_text(ClipboardType) const
{
    auto const* text = Chrome::clipboard();
    return Utf16String::from_utf8_with_replacement_character(StringView { text, __builtin_strlen(text) });
}

void Application::insert_clipboard_item(Web::Clipboard::SystemClipboardItem item)
{
    ic_format formats[IC_MAX_FORMATS];
    Vector<ByteString> mimes;
    u32 count = 0;
    for (auto const& representation : item.system_clipboard_representations) {
        auto const* data = representation.data.get_pointer<ByteString>();
        if (!data || count == IC_MAX_FORMATS)
            continue;
        mimes.append(representation.name.to_byte_string());
        formats[count].mime = nullptr;
        formats[count].data = data->characters();
        formats[count].size = data->length();
        ++count;
    }
    for (u32 i = 0; i < count; ++i)
        formats[i].mime = mimes[i].characters();
    if (count > 0)
        (void)ic_set(formats, count);
}

void Application::set_clipboard_text(String text, ClipboardType)
{
    insert_clipboard_item({ .system_clipboard_representations = { { .name = "text/plain"_string, .data = text.to_byte_string() } } });
}

// FIXME: Ask. Files go to the downloads folder.
NonnullRefPtr<Core::Promise<ByteString>> Application::ask_user_for_download_path(ByteString const& file) const
{
    (void)Core::System::mkdir(Core::StandardPaths::downloads_directory(), 0755);
    auto path = default_path_for_downloaded_file(file);
    if (path.is_error())
        return Core::Promise<ByteString>::rejected(path.release_error());
    return Core::Promise<ByteString>::resolved(path.value().string());
}

}

ErrorOr<int> ladybird_main(Main::Arguments arguments)
{
    AK::set_rich_debug_enabled(true);

    // What a login would have set, and where this system keeps fonts and certificates.
    auto set_default = [](char const* name, char const* value) { (void)setenv(name, value, 0); };
    set_default("HOME", access("/root", W_OK) == 0 || Core::System::mkdir("/root"sv, 0700).is_error() == false ? "/root" : "/tmp");
    set_default("FONTCONFIG_FILE", "/Apps/Ladybird/stuff/share/fonts.conf");   // ladybird.app sets the bundle's
    set_default("SSL_CERT_FILE", "/etc/ssl/certs/ca-certificates.crt");

    // How pages are painted: on the CPU, or through Skia on Vulkan (the GPU, when the system probe finds one; frames
    // are read back for the window until plans/ladybird-gpu.md step 3, so the CPU stays the default). LADYBIRD_PAINTING
    // (gpu or cpu) decides, else a word gpu or cpu in /ladybird.cfg at the root of the disk. --force-cpu-painting and
    // --disable-features=gpu_painting still work.
    static Vector<StringView> strings;
    for (auto string : arguments.strings)
        strings.append(string);
    auto word_of = [](StringView word) -> Optional<StringView> {
        if (word == "gpu"sv)
            return "gpu"sv;
        if (word == "cpu"sv)
            return "cpu"sv;
        return {};
    };
    StringView painting = "cpu"sv;
    StringView decided_by = "the default"sv;
    static ByteString config;
    if (auto const* env = getenv("LADYBIRD_PAINTING"); env && word_of(StringView { env, strlen(env) }).has_value()) {
        painting = *word_of(StringView { env, strlen(env) });
        decided_by = "LADYBIRD_PAINTING"sv;
    } else if (auto file = Core::File::open("/ladybird.cfg"sv, Core::File::OpenMode::Read); !file.is_error()) {
        if (auto contents = file.value()->read_until_eof(); !contents.is_error()) {
            config = ByteString { contents.value().bytes() };
            // Words split by blanks or '=' ("painting=gpu" works too); the last gpu or cpu counts.
            size_t at = 0;
            while (at < config.length()) {
                size_t end = at;
                while (end < config.length() && !is_ascii_space(config[end]) && config[end] != '=')
                    ++end;
                if (auto word = word_of(config.view().substring_view(at, end - at)); word.has_value()) {
                    painting = *word;
                    decided_by = "/ladybird.cfg"sv;
                }
                at = end + 1;
            }
        }
    }
    if (painting == "cpu"sv)
        strings.append("--force-cpu-painting"sv);
    dbgln("[gpu] ladybird: {} painting, decided by {} (gpu or cpu: LADYBIRD_PAINTING, or /ladybird.cfg)", painting == "gpu"sv ? "GPU"sv : "CPU"sv, decided_by);
    arguments.strings = strings.span();

    auto app = TRY(InstantOS::Application::create(arguments));
    auto const& options = WebView::Application::browser_options();
    if (options.headless_mode.has_value())
        return app->execute();

    InstantOS::Window window;
    if (!window.open(Core::EventLoop::current()))
        return Error::from_string_literal("No window: is the desktop running?");
    if (options.urls.is_empty()) {
        window.new_tab();
    } else {
        for (auto const& url : options.urls)
            window.add_tab(InstantOS::Tab::create(window), false).load_from_browser_ui(url);
        window.chrome().focus_page();
    }
    auto status = app->execute();
    window.finish();
    return status;
}
