#pragma once

// The browser's window as InstantOS draws it (the tab strip, the toolbar, the
// page, dialogs), on the desktop's UI library. Plain types only: Chrome.cpp is
// compiled against that library, whose names live in namespace std, and the
// rest of the front end against Ladybird's.

#include <stddef.h>
#include <stdint.h>

namespace Chrome {

struct Rect {
    int x, y, width, height;
};

// A key press or release on the page. `key` is a USB HID usage (std::KeyCode).
struct KeyInput {
    uint16_t key;
    bool down;
    bool repeat;
    bool shift, ctrl, alt;
    char text[8];   // UTF-8 that it types, "" if nothing
};

enum class MouseKind { Move, Down, Up, Wheel, Leave };

// The mouse on the page, in its pixels.
struct MouseInput {
    MouseKind kind;
    int x, y;
    uint16_t buttons;   // 1 left, 2 right, 4 middle: held now
    uint16_t button;    // the one that went down or up
    int clicks;
    int wheel;          // notches, positive away from the user
    bool shift, ctrl, alt;
};

// The newest frame of the page shown (BGRA, pitch in pixels); null: none yet.
struct Frame {
    const uint32_t* pixels;
    int pitch;
    int width, height;
};

enum class Dialog { Alert, Confirm, BeforeUnload };

// What the user does. Called from Browser::step().
class Delegate {
public:
    virtual ~Delegate() = default;
    virtual void navigate(const char* text) = 0;
    virtual void back() = 0;
    virtual void forward() = 0;
    virtual void reload() = 0;
    virtual void stop() = 0;
    virtual void zoom(int direction) = 0;   // 0: reset
    virtual void new_tab() = 0;
    virtual void close_tab(int index) = 0;
    virtual void select_tab(int index) = 0;
    virtual void find(const char* text) = 0;
    virtual void find_next(bool backwards) = 0;
    virtual void find_end() = 0;
    virtual void key(const KeyInput&) = 0;
    virtual void mouse(const MouseInput&) = 0;
    virtual void page_focus(bool focused) = 0;
    virtual void page_resized(int width, int height) = 0;
    virtual Frame frame() = 0;
    virtual void dialog_closed(Dialog, bool accepted) = 0;
    virtual void select_closed(int item) = 0;   // an index given to show_select, -1: none
    virtual bool close_window() = 0;            // true: the window may go
    // F11 while windowed: the whole window becomes the page, over the screen.
    virtual void user_fullscreen() = 0;
    // F11 in fullscreen (all: leave it), or Escape while a page holds it (that
    // page's fullscreen ends; a window the user made fullscreen stays so).
    virtual void leave_fullscreen(bool all) = 0;
};

class Browser {
public:
    static Browser* create(Delegate&);
    virtual ~Browser() = default;

    virtual bool open(int width, int height) = 0;
    virtual long event_handle() const = 0;
    // Does what there is to do; false once the window is closed.
    virtual bool step() = 0;
    // How long step() has nothing to do for; -1: until an event comes.
    virtual int wait_ms() const = 0;
    virtual void finish() = 0;

    virtual void set_tabs(const char* const* titles, int count, int active) = 0;
    virtual void set_url(const char* url, bool secure) = 0;
    virtual void set_state(bool loading, bool can_go_back, bool can_go_forward) = 0;
    virtual void set_window_title(const char* title) = 0;
    virtual void set_hover(const char* text) = 0;       // a link under the pointer, "" for none
    virtual void set_find_result(int current, int total) = 0;   // -1: none
    virtual void frame_changed(const Rect& damage) = 0;
    virtual void frame_changed() = 0;
    virtual Rect page_rect() const = 0;
    virtual void focus_page() = 0;
    virtual void focus_url() = 0;
    virtual void show_dialog(Dialog, const char* title, const char* message) = 0;
    virtual void show_select(int x, int y, int width, const char* const* items, const bool* enabled, int count, int selected) = 0;
    virtual void show_menu(int x, int y, const char* const* items, int count) = 0;   // answered by menu_chosen
    // The page over the whole screen without the tab strip and toolbar (the
    // compositor hides the frame and taskbar), or back. `escape_leaves`: a page
    // asked for it, so Escape is the window's (leave_fullscreen(false)).
    virtual void set_fullscreen(bool fullscreen, bool escape_leaves) = 0;
};

// The clipboard the window's own text fields use.
void set_clipboard(const char* text, size_t length);
const char* clipboard();

}
