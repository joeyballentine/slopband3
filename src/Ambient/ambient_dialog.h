#pragma once
#include <functional>
#include <memory>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>

// Ambient mode's screensaver (ambient.h): the music visualizer over the whole
// window, drawn from the song playing, with the song's name drifting about.
// It's over the game and the party's queue, under band3's own menus and
// banners, and takes no input.

namespace band3::ambient {

class AmbientDialog : public rex::ui::ImGuiDialog {
public:
    using DrawerGetter = std::function<rex::ui::ImmediateDrawer*()>;
    // `drawer` makes the picture's textures
    AmbientDialog(rex::ui::ImGuiDrawer* imgui_drawer, DrawerGetter drawer);
    ~AmbientDialog() override;

protected:
    void OnDraw(ImGuiIO& io) override;

private:
    struct State;
    DrawerGetter drawer_;
    std::unique_ptr<State> state_;
};

}  // namespace band3::ambient
