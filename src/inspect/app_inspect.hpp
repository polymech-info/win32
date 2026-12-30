#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace media::assistant::app_inspect {

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct ElementInfo {
    int index = 0;
    DWORD pid = 0;
    HWND hwnd = nullptr;
    std::wstring process;
    std::wstring window_title;
    std::wstring control_type;
    std::wstring name;
    std::wstring value;
    std::wstring automation_id;
    std::wstring class_name;
    std::wstring framework_id;
    std::wstring runtime_id;
    std::uint64_t process_start = 0;
    Rect rect;
    bool enabled = false;
    bool offscreen = false;
    bool focused = false;
    bool keyboard_focusable = false;
    bool has_invoke = false;
    bool has_value = false;
    bool has_text = false;
    bool has_selection_item = false;
    bool has_expand_collapse = false;
    bool has_scroll = false;
    bool has_toggle = false;
    bool password = false;
    std::wstring toggle_state;
    int native_hwnd = 0;
};

struct WindowDump {
    DWORD pid = 0;
    HWND hwnd = nullptr;
    std::wstring process;
    std::wstring title;
    Rect rect;
    Rect frame_rect; ///< Visible DWM frame; additive. `rect` stays GetWindowRect.
    std::vector<ElementInfo> elements;
    bool truncated = false; ///< True when the UIA walk hit Query::limit.
};

struct Query {
    bool foreground = false;
    DWORD pid = 0;
    HWND hwnd = nullptr;
    std::wstring process_contains;
    std::wstring title_contains;
    int limit = 500;
    bool probe_cells = false;
    /// Empty keeps the current dump. `clickable` keeps enabled, on-screen,
    /// named buttons / links / tabs / radios / checkboxes / switches / menu items.
    std::wstring view;
};

struct MarkdownOptions {
    std::wstring control_types_csv;
    int text_max_chars = 80;
};

bool dump_windows(const Query& query, std::vector<WindowDump>& out, std::string& err);
bool find_element_rect(const Query& query, int element_index, Rect& out, std::string& err);
std::string dump_windows_markdown(const std::vector<WindowDump>& windows, const MarkdownOptions& opts);
bool save_window_jpeg(HWND hwnd, Rect& out_rect, const std::wstring& out_path, int quality, std::string& err);
bool save_screen_rect_jpeg(const Rect& rect, const std::wstring& out_path, int quality, std::string& err);

/// Set the UIA Value pattern on an element identified by AutomationId.
/// Works for Edit (text/number), ComboBox, and any element that exposes IValueProvider.
bool set_element_value(const Query& query,
                       const std::wstring& automation_id,
                       const std::wstring& value,
                       std::string& err);

/// Toggle a CheckBox (or any element with IToggleProvider) to a desired on/off state.
bool set_element_checked(const Query& query,
                         const std::wstring& automation_id,
                         bool desired_checked,
                         std::string& err);

/// Select a ListItem by its Name property using ISelectionItemProvider::Select().
bool select_list_item(const Query& query,
                      const std::wstring& item_name,
                      std::string& err);

/// ExpandCollapse pattern: Expand() or Collapse() a UIA element by name within
/// a window resolved from @p query (pid / hwnd / title / process).
/// @p element_name   — case-insensitive substring against UIA element Name property.
/// @p element_control_type — optional control-type filter (e.g. L"SplitButton").
/// @p element_automation_id — optional AutomationId filter.
/// @p expand = true → Expand(), false → Collapse().
/// @p expanded_state — receives the resulting ExpandCollapseState name on success.
bool expand_collapse_element(const Query& query,
                             const std::wstring& element_name,
                             const std::wstring& element_control_type,
                             const std::wstring& element_automation_id,
                             bool expand,
                             std::string& expanded_state, std::string& err);

/// Dump the UIA sub-tree rooted at an element identified by name / control-type / automation-id.
/// Useful after expanding a dropdown: returns only the children of the matched element.
/// Falls back to full dump_windows if the element is not found.
bool dump_element_subtree(const Query& query,
                          const std::wstring& element_name,
                          const std::wstring& element_control_type,
                          const std::wstring& element_automation_id,
                          std::vector<WindowDump>& out, std::string& err);

bool is_clickable_view(const Query& query);
bool is_clickable_element(const ElementInfo& element);

/// Invoke a UIA element found by name / control type / automation id.
bool invoke_element(const Query& query,
                    const std::wstring& element_name,
                    const std::wstring& element_control_type,
                    const std::wstring& element_automation_id,
                    std::string& err);

/// True when ElementFromPoint at (x,y), walking parents, still lands on @p element.
bool point_hits_element(const ElementInfo& element, int x, int y, std::string& err);

/// Lightweight UIA element observation for remote tap auto-correction.
struct TapProbeElement {
    std::wstring control_type;
    std::wstring name;
    Rect rect;
    bool has_clickable_point = false;
    int clickable_x = 0;
    int clickable_y = 0;
    bool enabled = false;
    bool offscreen = false;
    bool keyboard_focusable = false;
    bool password = false;
    bool has_invoke = false;
    bool has_toggle = false;
    bool has_selection_item = false;
    bool has_expand_collapse = false;
    bool has_value = false;
    bool has_text = false;
};

struct TapProbeResult {
    bool has_direct = false;
    TapProbeElement direct;
    std::vector<TapProbeElement> nearby;
};

/// Fast, time-bounded UIA probe around screen point (x, y) for tap snapping.
/// Checks the deepest element under (x, y) and, when non-interactive, samples
/// nearby children and a compact ring within @p radius_px (budgeted to ~max_ms).
bool probe_tap_neighborhood(int x,
                            int y,
                            HWND target_hwnd,
                            int radius_px,
                            TapProbeResult& out,
                            int max_ms = 35);

} // namespace media::assistant::app_inspect
