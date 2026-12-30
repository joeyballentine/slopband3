#include "party_mode.h"
#include <algorithm>

namespace band3::party {

namespace {

constexpr Item kItems[] = {
    {"career", "Career", "Main menu",
     "Hide Career on the main menu, including Tour, Road Challenges and Goals.", true},
    {"training", "Training", "Main menu",
     "Hide Training on the main menu: the trainers, practice, Pro song lessons and drum freestyle.",
     true},
    {"play_a_show", "Play a Show", "Main menu",
     "Hide Play a Show, the bottom button on Rock Band 3 Deluxe's main menu.", true, true},
    {"music_store", "Music Store", "Main menu",
     "Hide the Music Store, the bottom button on the original game's main menu. The store isn't "
     "available in band3.",
     true},
    {"options", "Options", "Overshell",
     "Hide Options in each player's Start menu, on the menus and while a song is paused: audio "
     "and video settings, calibration, modifiers, credits, and Rock Band 3 Deluxe's settings.",
     true},
    {"quit", "Quit", "Main menu", "Hide the main menu's Quit button.", true},
    {"head_to_head", "Head to Head", "Play Now",
     "Hide Head to Head in Play Now. It only shows there while the Head to Head setting is on."},
    {"pc_menu", "PC Menu", "Overshell",
     "Hide PC Menu in each player's Start menu, and turn off the controller shortcut for the "
     "pause menu and the Instrument Lab (press both sticks). Escape on the keyboard still opens "
     "the pause menu.",
     true},
    {"power_off", "Turn Off Controller", "Overshell",
     "Hide Turn Off Controller in each player's Start menu, for Xbox 360 wireless controllers."},
    {"quit_song", "Quit song", "Song pause",
     "Hide Quit in a song's pause menu, so players can't end the song or setlist. Also hides End "
     "Game, which holds Skip Song and Quit where songs can be skipped."},
    {"restart_song", "Restart song", "Song pause", "Hide Restart in a song's pause menu."},
    {"deluxe_settings", "Deluxe Settings", "Overshell",
     "Hide Rock Band 3 Deluxe's settings in the game's Options (Start menu). Hiding Options hides "
     "these too.",
     false, true},
};

constexpr std::string_view kPlayNow = "mb_playnow.btn";
constexpr std::string_view kMusicStore = "mb_musicstore.btn";

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

size_t ItemOrder(std::string_view id) {
    for (size_t i = 0; i < std::size(kItems); i++) {
        if (kItems[i].id == id) return i;
    }
    return std::size(kItems);
}

}  // namespace

std::span<const Item> Items() { return kItems; }

const Item* FindItem(std::string_view id) {
    for (const Item& item : kItems) {
        if (item.id == id) return &item;
    }
    return nullptr;
}

std::string DefaultList() {
    std::string out;
    for (const Item& item : kItems) {
        if (!item.by_default) continue;
        if (!out.empty()) out += ';';
        out += item.id;
    }
    return out;
}

std::vector<std::string> SplitList(std::string_view list) {
    std::vector<std::string> out;
    while (true) {
        const size_t end = list.find(';');
        const std::string_view id = Trim(list.substr(0, end));
        if (!id.empty() && std::ranges::find(out, id) == out.end()) out.emplace_back(id);
        if (end == std::string_view::npos) break;
        list.remove_prefix(end + 1);
    }
    return out;
}

std::string JoinList(std::vector<std::string> ids) {
    // the known ones in the page's order; the others after them, as they were
    std::ranges::stable_sort(ids, {}, [](const std::string& id) { return ItemOrder(id); });
    std::string out;
    std::vector<std::string> seen;
    for (const std::string& id : ids) {
        if (id.empty() || std::ranges::find(seen, id) != seen.end()) continue;
        seen.push_back(id);
        if (!out.empty()) out += ';';
        out += id;
    }
    return out;
}

bool InList(std::string_view list, std::string_view id) {
    const std::vector<std::string> ids = SplitList(list);
    return std::ranges::find(ids, id) != ids.end();
}

std::string ToggleItem(std::string_view list, std::string_view id) {
    std::vector<std::string> ids = SplitList(list);
    const auto found = std::ranges::find(ids, id);
    if (found != ids.end()) {
        ids.erase(found);
    } else if (!Trim(id).empty()) {
        ids.emplace_back(Trim(id));
    }
    return JoinList(std::move(ids));
}

Hidden::Hidden(bool party_mode, std::string_view list) {
    if (party_mode) ids_ = SplitList(list);
}

bool Hidden::operator()(std::string_view id) const {
    return !id.empty() && std::ranges::find(ids_, id) != ids_.end();
}

std::string_view MainButtonItem(std::string_view button, bool deluxe) {
    if (button == "mb_career.btn") return "career";
    if (button == "mb_trainers.btn") return "training";
    if (button == kMusicStore) return deluxe ? "play_a_show" : "music_store";
    if (button == "mb_exit.btn") return "quit";
    return {};
}

std::vector<std::string_view> HiddenMainButtons(const Hidden& hidden, bool deluxe) {
    std::vector<std::string_view> out;
    for (const std::string_view button : kMainButtons) {
        if (hidden(MainButtonItem(button, deluxe))) out.push_back(button);
    }
    return out;
}

std::optional<std::string_view> FocusAway(std::string_view focused,
                                          std::span<const std::string_view> hidden_buttons) {
    if (std::ranges::find(hidden_buttons, focused) == hidden_buttons.end()) return std::nullopt;
    const auto at = std::ranges::find(kMainButtons, focused);
    if (at == std::end(kMainButtons)) return std::nullopt;
    const auto shown = [&](std::string_view b) {
        return std::ranges::find(hidden_buttons, b) == hidden_buttons.end();
    };
    for (auto it = at + 1; it != std::end(kMainButtons); ++it) {
        if (shown(*it)) return *it;
    }
    for (auto it = at; it != std::begin(kMainButtons);) {
        --it;
        if (shown(*it)) return *it;
    }
    return kPlayNow;
}

std::vector<std::string_view> NavOrder(std::span<const std::string_view> hidden_buttons) {
    std::vector<std::string_view> out;
    for (const std::string_view button : kMainButtons) {
        if (button == kPlayNow || std::ranges::find(hidden_buttons, button) == hidden_buttons.end()) {
            out.push_back(button);
        }
    }
    return out;
}

std::string MainMenuScript(std::span<const std::string_view> hidden_buttons) {
    std::string out = "{do";
    for (const std::string_view button : kMainButtons) {
        // the buttons an item names, whichever game
        if (MainButtonItem(button, false).empty() && MainButtonItem(button, true).empty()) continue;
        const std::string b(button);
        const std::string var = "$band3_party_" + std::string(button.substr(0, button.find('.')));
        const bool quit = button == "mb_exit.btn";
        if (const auto focus = FocusAway(button, hidden_buttons)) {
            out += " {if {exists " + b + "} {if {== {$this focus_name} " + b + "} {$this set_focus " +
                   std::string(*focus) + "}} {$this disable " + b + "} {" + b + " set_showing 0}";
            if (quit) out += " {if {exists mb_exit.grp} {mb_exit.grp set_showing 0}}";
            out += " {set " + var + " 1}}";
        } else {
            out += " {if {&& " + var + " {== {$this get_state} 1}} {set " + var + " 0} {if {exists " + b +
                   "} {$this enable " + b + "} {" + b + " set_showing 1}}";
            if (quit) out += " {if {exists mb_exit.grp} {mb_exit.grp set_showing 1}}";
            out += "}";
        }
    }
    // close the gaps: each shown button's group rises a row for each hidden
    // button above it, from the group's height as first seen (Play Now, the
    // top one, never moves). The group, not the button: the menu's transition
    // animations key the buttons' own positions, and put them back on every
    // change of menu level.
    int above = 0;
    for (const std::string_view button : kMainButtons) {
        const bool hidden = std::ranges::find(hidden_buttons, button) != hidden_buttons.end();
        if (button != kPlayNow) {
            const std::string name(button.substr(0, button.find('.')));
            const std::string g = name + ".grp";
            const std::string z = "$band3_party_z_" + name;
            const std::string seen = "$band3_party_zseen_" + name;
            out += " {if {exists " + g + "} {if {! " + seen + "} {set " + z + " {" + g +
                   " get_local_pos_index 2}} {set " + seen + " 1}}";
            if (!hidden) {
                out += " {" + g + " set_local_pos_index 2 {+ " + z + " " + std::to_string(above * kMainRowHeight) +
                       "}}";
            }
            out += "}";
        }
        if (hidden) above++;
    }
    return out + "}";
}

std::string_view EntryItem(std::string_view list, std::string_view entry) {
    if (list == "options.lst") {
        if (entry == "overshell_game_options") return "options";
        if (entry == kPcMenuEntry) return "pc_menu";
        if (entry == kPowerOffEntry) return "power_off";
        if (entry == "overshell_restart") return "restart_song";
        // the song's quit tokens (config/modes.dta's pause_menu_quit_token:
        // overshell_quit, overshell_quit_campaign, _tour, _freestyle), the
        // trainers' (pause_quit, as the main menu's set_return_info names it),
        // and End Game, the one that holds Quit where songs can be skipped
        if (entry.starts_with("overshell_quit") || entry == "pause_quit" || entry == "overshell_end_game") {
            return "quit_song";
        }
        return {};
    }
    if (list == "game_options.lst") {
        if (entry == "overshell_rb3esettings") return "deluxe_settings";
        return {};
    }
    return {};
}

std::vector<size_t> EntriesToRemove(std::string_view list, std::span<const std::string_view> entries,
                                    const Hidden& hidden) {
    std::vector<size_t> out;
    if (!hidden.Any()) return out;
    for (size_t i = entries.size(); i-- > 0;) {
        if (hidden(EntryItem(list, entries[i]))) out.push_back(i);
    }
    return out;
}

bool ChordAllowed(const Hidden& hidden) { return !hidden("pc_menu"); }

}  // namespace band3::party
