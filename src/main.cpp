#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>

#include <optional>
#include <thread>
#include <unordered_set>

#include "lineart.hpp"

using namespace geode::prelude;

namespace {

lineart::Settings readSettings() {
    auto mod = Mod::get();
    auto integer = [&](char const* key) { return static_cast<int>(mod->getSettingValue<int64_t>(key)); };
    auto real = [&](char const* key) { return static_cast<float>(mod->getSettingValue<double>(key)); };

    lineart::Settings s;
    auto mode = mod->getSettingValue<std::string>("mode");
    s.mode = mode == "ink" ? lineart::Mode::Ink
           : mode == "outlines" ? lineart::Mode::Outlines
           : lineart::Mode::Auto;
    s.resolution = integer("detail");
    s.sensitivity = real("sensitivity");
    s.fill = real("fill");
    s.tolerance = real("simplify");
    s.lineWidth = real("line-width");
    s.maxObjects = integer("max-objects");
    s.fps = integer("gif-fps");
    s.maxFrames = integer("gif-max-frames");
    s.background = mod->getSettingValue<bool>("background");
    s.circles = mod->getSettingValue<bool>("circles");
    s.colorFill = mod->getSettingValue<bool>("color-fill");
    s.maxColors = integer("max-colors");
    return s;
}

void setChannel(GJEffectManager* manager, int id, ccColor3B color) {
    auto action = manager->getColorAction(id);
    if (!action) {
        action = ColorAction::create();
        manager->setColorAction(action, id);
    }
    action->m_colorID = id;
    action->m_color = action->m_fromColor = action->m_toColor = color;
    action->m_fromOpacity = action->m_toOpacity = action->m_currentOpacity = 1.f;
    action->m_blending = false;
    action->m_copyID = 0;
    action->m_playerColor = 0;
}

/// Gives each fill colour a channel that nothing else in the level relies on.
std::optional<std::vector<int>> assignChannels(
    LevelEditorLayer* editor, std::vector<std::array<uint8_t, 3>> const& palette
) {
    std::vector<int> channels;
    if (palette.empty()) return channels;
    auto saved = editor->m_levelSettings->m_effectManager;

    std::unordered_set<int> taken;
    auto reference = [&](GJSpriteColor* color) {
        if (color) taken.insert(color->m_colorID ? color->m_colorID : color->m_defaultColorID);
    };
    for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
        reference(object->m_baseColor);
        reference(object->m_detailColor);
        taken.insert(object->m_targetColor); // colour triggers
        if (auto trigger = typeinfo_cast<EffectGameObject*>(object)) {
            taken.insert(trigger->m_copyColorID);
            if (object->m_objectID == 1006) taken.insert(trigger->m_targetGroupID); // pulse
        }
    }
    for (int id = 1; id <= 999; id++) {
        auto action = saved->getColorAction(id);
        if (action && action->m_copyID) taken.insert(action->m_copyID);
    }

    for (auto const& rgb : palette) {
        ccColor3B color{ rgb[0], rgb[1], rgb[2] };
        // black and white already have permanent channels
        if (std::max({ rgb[0], rgb[1], rgb[2] }) < 16) { channels.push_back(1010); continue; }
        if (std::min({ rgb[0], rgb[1], rgb[2] }) > 239) { channels.push_back(1011); continue; }

        int found = 0;
        // first a free channel already holding this colour (re-imports), else a blank one
        for (int pass = 0; pass < 2 && !found; pass++) {
            for (int id = 999; id > 0 && !found; id--) {
                if (taken.contains(id)) continue;
                auto action = saved->getColorAction(id);
                bool blank = !action || !action->isInUse();
                bool same = action && !action->m_blending && !action->m_copyID
                    && action->m_playerColor < 1 && action->m_fromOpacity == 1.f
                    && action->m_fromColor.r == color.r && action->m_fromColor.g == color.g
                    && action->m_fromColor.b == color.b;
                if (pass == 0 ? same : blank) found = id;
            }
        }
        if (!found) return std::nullopt;
        taken.insert(found);
        channels.push_back(found);
        setChannel(saved, found, color);
        if (editor->m_effectManager != saved) setChannel(editor->m_effectManager, found, color);
    }
    return channels;
}

void showError(std::string const& message) {
    FLAlertLayer::create("Line Art", message, "OK")->show();
}

} // namespace

class $modify(LineArtEditorUI, EditorUI) {
    struct Fields {
        async::TaskHolder<file::PickResult> picker;
        bool busy = false;
    };

    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;

        if (auto menu = this->getChildByID("editor-buttons-menu")) {
            auto label = CCLabelBMFont::create("Art", "bigFont.fnt");
            auto button = CCMenuItemSpriteExtra::create(
                EditorButtonSprite::create(label, EditorBaseColor::Green),
                this, menu_selector(LineArtEditorUI::onLineArt)
            );
            button->setID("import-button"_spr);
            button->setContentWidth(37.f); // same slot width as the stock buttons
            menu->addChild(button);
            menu->updateLayout();
        }
        return true;
    }

    void onLineArt(CCObject*) {
        if (m_fields->busy) return;
        createQuickPopup(
            "Line Art", "Turn a picture or GIF into line art.", "Settings", "Choose File",
            [self = Ref(this)](auto, bool choose) {
                if (choose) self->pickFile();
                else openSettingsPopup(Mod::get());
            }
        );
    }

    void pickFile() {
        file::FilePickOptions options;
        options.filters.push_back({
            .description = "Images",
            .files = { "*.png", "*.jpg", "*.jpeg", "*.gif", "*.bmp" },
        });
        // the holder cancels the task if the editor closes, so `this` stays safe
        m_fields->picker.spawn(
            file::pick(file::PickMode::OpenFile, std::move(options)),
            [this](file::PickResult result) {
                if (result.isErr()) return showError(result.unwrapErr());
                if (auto path = std::move(result).unwrap()) this->startConversion(*path);
            }
        );
    }

    void startConversion(asp::fs::Path const& path) {
        auto read = file::readBinary(path);
        if (read.isErr()) return showError("Could not read that file.");

        m_fields->busy = true;
        Ref<Notification> spinner = Notification::create("Tracing lines...", NotificationIcon::Loading, 0.f);
        spinner->show();

        // Heavy work runs off the main thread so the game doesn't freeze.
        std::thread([weak = WeakRef(this), data = std::move(read).unwrap(),
                     settings = readSettings(), spinner = std::move(spinner)]() mutable {
            lineart::Image image;
            auto error = lineart::loadImage(data.data(), data.size(), image);
            lineart::Result result;
            if (error.empty()) result = lineart::convert(image, settings);

            queueInMainThread([weak = std::move(weak), spinner = std::move(spinner),
                               error = std::move(error), result = std::move(result)]() mutable {
                spinner->hide();
                auto self = weak.lock();
                if (!self || !self->getParent()) return; // editor was closed
                self->m_fields->busy = false;
                if (!error.empty()) return showError(error);
                self->confirm(std::move(result));
            });
        }).detach();
    }

    void confirm(lineart::Result result) {
        bool empty = result.statics.empty() && result.palette.empty();
        for (auto const& frame : result.frames) empty = empty && frame.empty();
        if (empty) {
            return showError("No lines found. Try a higher <cy>sensitivity</c> or another <cy>mode</c>.");
        }

        auto text = fmt::format(
            "<cy>{}</c> objects\n{} x {} trace ({})",
            result.objectCount(), result.width, result.height,
            result.inkMode ? "line art" : "outlines"
        );
        if (!result.palette.empty()) {
            text += fmt::format("\n{} fill colours", result.palette.size());
        }
        if (result.animated()) {
            text += fmt::format(
                "\n{} frames, {:.1f} fps, {} groups\nStored frames: {}",
                result.frames.size(), 1.f / result.tickSeconds, result.groupsNeeded(),
                Mod::get()->getSettingValue<bool>("spread-frames") ? "spread out" : "stacked"
            );
        }
        if (result.objectCount() > static_cast<size_t>(Mod::get()->getSettingValue<int64_t>("max-objects"))) {
            text += "\n<cr>Over your object limit, even at low detail.</c>";
        }

        createQuickPopup(
            "Line Art", text, "Cancel", "Place",
            [self = Ref(this), result = std::move(result)](auto, bool place) {
                if (place) self->place(result);
            }
        );
    }

    void place(lineart::Result const& result) {
        auto editor = m_editorLayer;
        auto mod = Mod::get();

        lineart::Placement at;
        float blocks = static_cast<float>(mod->getSettingValue<int64_t>("size-blocks"));
        at.unit = blocks * 30.f / std::max(result.width, result.height);
        at.lineColor = static_cast<int>(mod->getSettingValue<int64_t>("line-color"));
        at.backColor = static_cast<int>(mod->getSettingValue<int64_t>("background-color"));

        // centre on the current view, but never below the ground or before the level start
        auto window = CCDirector::get()->getWinSize();
        auto centre = editor->m_objectLayer->convertToNodeSpace(ccp(window.width / 2, window.height / 2));
        at.left = std::max(centre.x - result.width * at.unit / 2, 4 * at.unit);
        at.top = std::max(centre.y + result.height * at.unit / 2, (result.height + 4) * at.unit);

        std::unordered_set<int> taken;
        for (int i = 0; i < result.groupsNeeded(); i++) {
            int id = editor->getNextFreeGroupID(taken);
            if (id <= 0 || id > 9999 || !taken.insert(id).second) {
                return showError("Not enough free group IDs in this level.");
            }
            at.groups.push_back(id);
        }

        at.spread = mod->getSettingValue<bool>("spread-frames");
        // spread frames sit closer to the art, so they're easy to scroll to
        at.parkOffset = at.spread ? 1800.f : 6000.f;

        auto channels = assignChannels(editor, result.palette);
        if (!channels) return showError("Not enough free colour channels in this level.");
        at.channels = std::move(*channels);

        auto created = editor->createObjectsFromString(lineart::makeLevelString(result, at), true, true);
        if (!created || created->count() == 0) return showError("The editor created no objects.");

        // one undo step removes the whole import
        editor->addToUndoList(UndoObject::createWithArray(created, UndoCommand::Paste), false);
        // select everything except the level-start trigger, so it can be moved as one piece
        auto movable = CCArray::create();
        for (auto object : CCArrayExt<GameObject*>(created)) {
            bool starter = object->m_objectID == 1268 && object->m_groupCount == 0;
            if (!starter) movable->addObject(object);
        }
        this->deselectAll();
        this->selectObjects(movable, true);
        this->updateButtons();
        this->updateObjectInfoLabel();

        Notification::create(
            fmt::format("Placed {} objects", created->count()), NotificationIcon::Success
        )->show();
    }
};
