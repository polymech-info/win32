#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

namespace media::assistant::app_hud {

/// Opt-in computer-use feedback. Default is off so existing CLI / agent
/// sessions keep the current silent pointer behaviour.
void configure(bool enabled, std::string label_utf8 = {});
bool enabled() noexcept;

void begin();
void end();
void set_status(std::string detail_utf8);
void set_target(const RECT& screen_rect);
void clear_target();
void note_pointer(int x, int y);

class Session {
public:
    Session(bool want, std::string label_utf8 = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

private:
    bool active_ = false;
};

} // namespace media::assistant::app_hud
