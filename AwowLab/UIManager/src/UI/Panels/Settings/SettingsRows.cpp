#include "UI/Panels/Settings/SettingsRows.h"

#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/BrowserHelper.h"
#include "Core/FileDialog.h"
#include "Core/LocalizationManager.h"
#include "Core/Settings/SettingsBackup.h"
#include "Core/Tools/ToolsFolder.h"
#include "Parser/SpecializationColors.h"
#include "UI/ActorAppearanceSettings.h"
#include "UI/CameraSettings.h"
#include "UI/FacingIndicatorSettings.h"
#include "UI/NameplateSettings.h"
#include "Core/NoteIconOverlay.h"
#include "AwlUI/Format.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <string>

namespace settings_ui {

namespace {

namespace T = awlui::theme;
using awlui::TextRole;
using settings_backup::Category;
using settings_backup::SettingsBackup;

constexpr float kRowHeight = 40.0f;
constexpr float kIndentLabel = 144.0f;   // the label column of an indented row, so values line up
constexpr float kSliderWidth = 300.0f;
constexpr float kSliderMin = 160.0f;
constexpr float kSectionGap = 8.0f;

// "1.0x", with the times sign
constexpr const char* kTimesFormat = "%.1f\xC3\x97";

bool differs(float a, float b) {
    return std::fabs(a - b) > 0.001f;
}

// A section's caption, 8 above every section but the first
void section(const char* label, bool first, float width, const char* state = nullptr) {
    const float s = awlui::Scale();
    if (!first) awlui::Gap(kSectionGap * s);
    awlui::SectionCaption(label, state, T::TextMuted, width);
}

awlui::FormRowSpec rowSpec(const char* label, bool yours, int indent = 0) {
    const float s = awlui::Scale();
    awlui::FormRowSpec spec;
    spec.label = label;
    spec.height = kRowHeight * s;
    spec.indent = indent;
    if (indent > 0) spec.labelWidth = kIndentLabel * s;
    if (yours) {
        spec.source = L("settings.yours");
        spec.sourceIsUser = true;
        spec.revertLabel = L("common.use_the_default");
    }
    return spec;
}

float sliderWidth(const awlui::FormRowFrame& frame) {
    const float s = awlui::Scale();
    return std::clamp(frame.valueWidth, kSliderMin * s, kSliderWidth * s);
}

// Room for a glyph row hanging below a 40 row's control line (its name
// line, any further lines of cells), as blank hint lines the row grows by.
// `glyphHeight` is the whole glyph row's; its first line of cells sits on
// the control line, 6 under the row's top, and 6 is kept under its end.
std::string roomBelow(float glyphHeight) {
    const float s = awlui::Scale();
    const float line = awlui::LineHeight(TextRole::Caption);
    const float extra = 6.0f * s + glyphHeight + 6.0f * s - kRowHeight * s - T::SpaceXS * s;
    const int lines = std::max(1, static_cast<int>(std::ceil(extra / line - 0.05f)));
    std::string text = " ";
    for (int i = 1; i < lines; ++i) text += "\n ";
    return text;
}

}  // namespace

// --- Shapes -----------------------------------------------------------------------

const char* const* shapeNames() {
    static const char* names[12];
    static const char* const keys[12] = {"shape.sphere", "shape.cube",     "shape.shield",  "shape.cross",
                                         "shape.sword",  "shape.bow",      "common.cone",    "shape.cylinder",
                                         "shape.diamond", "shape.pyramid", "common.star",    "shape.spec_icon"};
    for (int i = 0; i < 12; ++i) names[i] = L(keys[i]);
    return names;
}

namespace {

// A row of the twelve shapes. True when it changed.
bool shapeRow(const char* label, const char* id, ActorShape* shape, ActorShape fallback, int indent, float width) {
    const float s = awlui::Scale();
    awlui::PushId(id);
    awlui::FormRowSpec spec = rowSpec(label, *shape != fallback, indent);
    awlui::GlyphRowSpec glyphs;
    glyphs.nameCurrent = true;
    // The cells start where the value column does: work out how many fit
    // before the row is drawn, for the room it needs
    const float labelW = indent > 0 ? kIndentLabel * s : T::FormLabelWidth * s;
    const float revertRoom = awlui::ButtonWidth(L("common.use_the_default"), awlui::ButtonSize::Md, false, false,
                                                awlui::ButtonVariant::Link) + 12.0f * s;
    glyphs.wrapWidth = std::max(width - labelW - indent * 24.0f * s - revertRoom, T::GlyphCell * s);
    const float controlH = T::ControlHeight * s;
    const std::string room = roomBelow(awlui::GlyphRowHeight(glyphs, 12));
    spec.hint = room.c_str();
    const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
    bool changed = false;
    if (frame.reverted) {
        *shape = fallback;
        changed = true;
    }
    awlui::BeginRowValue(frame, controlH);
    int current = static_cast<int>(*shape);
    if (awlui::GlyphRow("##cells", awlui::ActorShapeGlyphFn, 12, shapeNames(), &current, glyphs)) {
        *shape = static_cast<ActorShape>(current);
        changed = true;
    }
    awlui::EndRowValue();
    awlui::PopId();
    return changed;
}

// A slider row; true when it changed
bool sliderRow(const char* label, const char* id, float* value, float fallback, awlui::SliderSpec slider,
               int indent, float width, const char* hint = nullptr, const char* help = nullptr) {
    awlui::PushId(id);
    awlui::FormRowSpec spec = rowSpec(label, differs(*value, fallback), indent);
    spec.hint = hint;
    spec.help = help;
    const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
    bool changed = false;
    if (frame.reverted) {
        *value = fallback;
        changed = true;
    }
    slider.width = sliderWidth(frame);
    slider.resetTo = &fallback;
    awlui::BeginRowValue(frame);
    changed = awlui::SliderFloat("##slider", value, slider) || changed;
    awlui::EndRowValue();
    awlui::PopId();
    return changed;
}

bool toggleRow(const char* label, const char* id, bool* value, bool fallback, float width,
               const char* hint = nullptr) {
    awlui::PushId(id);
    awlui::FormRowSpec spec = rowSpec(label, *value != fallback);
    spec.hint = hint;
    const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
    bool changed = false;
    if (frame.reverted) {
        *value = fallback;
        changed = true;
    }
    awlui::BeginRowValue(frame, 18.0f * awlui::Scale());
    changed = awlui::Toggle("##toggle", value) || changed;
    awlui::EndRowValue();
    awlui::PopId();
    return changed;
}

// The class colours in the game's order, keyed the way the appearance
// settings keep classes
struct ClassEntry {
    const char* key;
    parser::WowClass wowClass;
    parser::ClassColor colour;
};
constexpr ClassEntry kClasses[13] = {
    {"Warrior", parser::WowClass::Warrior, parser::ClassColors::Warrior},
    {"Paladin", parser::WowClass::Paladin, parser::ClassColors::Paladin},
    {"Hunter", parser::WowClass::Hunter, parser::ClassColors::Hunter},
    {"Rogue", parser::WowClass::Rogue, parser::ClassColors::Rogue},
    {"Priest", parser::WowClass::Priest, parser::ClassColors::Priest},
    {"DeathKnight", parser::WowClass::DeathKnight, parser::ClassColors::DeathKnight},
    {"Shaman", parser::WowClass::Shaman, parser::ClassColors::Shaman},
    {"Mage", parser::WowClass::Mage, parser::ClassColors::Mage},
    {"Warlock", parser::WowClass::Warlock, parser::ClassColors::Warlock},
    {"Monk", parser::WowClass::Monk, parser::ClassColors::Monk},
    {"Druid", parser::WowClass::Druid, parser::ClassColors::Druid},
    {"DemonHunter", parser::WowClass::DemonHunter, parser::ClassColors::DemonHunter},
    {"Evoker", parser::WowClass::Evoker, parser::ClassColors::Evoker},
};

}  // namespace

// The swatch panel's preset rows, shared with the Shape and colour sheet:
// the class colours, and the eight slots the user saves colours in
ColourPresets::ColourPresets(ActorAppearanceSettings* appearance) : appearance_(appearance) {
    for (int i = 0; i < 13; ++i) {
        classColours_[i] = ImVec4(kClasses[i].colour.rf(), kClasses[i].colour.gf(), kClasses[i].colour.bf(), 1.0f);
        classNames_[i] = parser::getWowClassName(kClasses[i].wowClass);
    }
    presets_[0].label = L("common.classes");
    presets_[0].colours = classColours_;
    presets_[0].names = classNames_;
    presets_[0].count = 13;
    if (appearance_) {
        const auto& saved = appearance_->getRoleDefaults().customColors;
        for (size_t i = 0; i < saved.size() && i < 8; ++i) {
            slots_[i] = saved[i].isSet ? ImVec4(saved[i].r, saved[i].g, saved[i].b, 1.0f) : ImVec4(0, 0, 0, 0);
        }
    }
}

void ColourPresets::apply(awlui::ColourSwatchSpec& spec) {
    spec.presets = presets_;
    spec.presetCount = 1;
    spec.saveSlots = slots_;
    spec.saveSlotCount = 8;
    spec.saveLabel = L("look.preset_saved");
    spec.saveTooltip = L("look.preset_saved_tip");
}

bool ColourPresets::keep(const awlui::ColourSwatchResult& result) {
    if (result.savedSlot < 0 || result.savedSlot >= 8 || !appearance_) return false;
    auto& saved = appearance_->getRoleDefaults().customColors[static_cast<size_t>(result.savedSlot)];
    const ImVec4 c = slots_[result.savedSlot];
    saved.r = c.x;
    saved.g = c.y;
    saved.b = c.z;
    saved.isSet = true;
    return true;
}

// --- Counting and resetting ----------------------------------------------------------

int changedCount(const Context& context, Tab tab) {
    switch (tab) {
        case Tab::Display: {
            int count = 0;
            if (context.appearance) {
                count += roleDefaultsDifferences(context.appearance->getRoleDefaults());
                count += context.appearance->classColourCount() > 0 ? 1 : 0;
            }
            if (context.camera) count += cameraDifferences(*context.camera);
            count += NoteIconOverlay::shown() ? 0 : 1;
            return count;
        }
        case Tab::Nameplates:
            return (context.nameplates ? nameplateDifferences(*context.nameplates) : 0) +
                   (context.facing ? facingDifferences(*context.facing) : 0);
        case Tab::Backup:
            return 0;
    }
    return 0;
}

void resetTab(Context& context, Tab tab) {
    if (tab == Tab::Display) {
        if (context.appearance) {
            RoleDefaults& roles = context.appearance->getRoleDefaults();
            const auto saved = roles.customColors;
            roles = RoleDefaults();
            roles.customColors = saved;
            context.appearance->clearClassColours();
            if (context.appearanceChanged) context.appearanceChanged();
        }
        NoteIconOverlay::setShown(true);
        if (context.camera) {
            const CameraSettings fresh;
            context.camera->panSensitivity = fresh.panSensitivity;
            context.camera->followSpeed = fresh.followSpeed;
        }
        if (context.sceneChanged) context.sceneChanged();
    } else if (tab == Tab::Nameplates) {
        if (context.nameplates) *context.nameplates = NameplateSettings();
        if (context.facing) {
            const float opacity = context.facing->opacity;
            *context.facing = FacingIndicatorSettings();
            context.facing->opacity = opacity;
        }
        if (context.sceneChanged) context.sceneChanged();
    }
}

// --- Text size ---------------------------------------------------------------------

void textSizeRow(float width) {
    awlui::FormRowSpec spec;
    spec.label = L("settings.text_size");
    spec.height = kRowHeight * awlui::Scale();
    const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
    const ImVec2 back = awlui::Cursor();
    awlui::MoveTo(ImVec2(frame.value.x, frame.value.y - awlui::CountTabsHeight() * 0.5f));
    awlui::UiScaleTabs("##text_size");
    const char* reset = L("settings.text_size_reset");
    awlui::TextAt(ImVec2(frame.max.x - awlui::TextWidth(TextRole::Caption, reset),
                         frame.value.y - awlui::LineHeight(TextRole::Caption) * 0.5f),
                  TextRole::Caption, reset, 0.0f, T::TextMuted);
    awlui::MoveTo(back);
}

// --- Display ---------------------------------------------------------------------------

namespace {

// The glyph of a unit's shape in its colour, at a place
template <int Kind>
void shapeIcon(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    awlui::ActorShapeGlyphFn(draw, ImVec2(topLeft.x + size * 0.5f, topLeft.y + size * 0.5f), size, Kind, colour);
}
constexpr awlui::IconFn kShapeIcons[12] = {shapeIcon<0>, shapeIcon<1>, shapeIcon<2>, shapeIcon<3>,
                                           shapeIcon<4>, shapeIcon<5>, shapeIcon<6>, shapeIcon<7>,
                                           shapeIcon<8>, shapeIcon<9>, shapeIcon<10>, shapeIcon<11>};

void changedUnitRows(Context& context, float width) {
    const float s = awlui::Scale();
    const float rowH = 32.0f * s;
    const char* edit = L("common.edit");
    const char* revert = L("common.use_the_default");
    const float editW = awlui::ButtonWidth(edit, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
    const float revertW = awlui::ButtonWidth(revert, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
    int index = 0;
    std::string clearKey;
    bool clearByName = false;
    for (const ChangedUnit& unit : context.changedUnits) {
        awlui::PushId(index++);
        const ImVec2 min = awlui::Cursor();
        const float midY = min.y + rowH * 0.5f;
        const float icon = 16.0f * s;
        const int shape = std::clamp(unit.shape, 0, 11);
        awlui::DrawIcon(kShapeIcons[shape], ImVec2(min.x, midY - icon * 0.5f), icon, unit.colour);
        const ImVec4 nameColour = unit.isPlayer ? T::ClassTextColour(unit.colour) : T::TextPrimary;
        const float nameX = min.x + icon + 10.0f * s;
        const float linksW = editW + revertW + 16.0f * s;
        const float nameRoom = std::max(width - (nameX - min.x) - linksW - 120.0f * s, 40.0f * s);
        awlui::TextAt(ImVec2(nameX, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                      unit.name.c_str(), nameRoom, nameColour);
        const float whatX = nameX + std::min(awlui::TextWidth(TextRole::Body, unit.name.c_str()), nameRoom) + 10.0f * s;
        awlui::TextAt(ImVec2(whatX, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption,
                      unit.what.c_str(), std::max(min.x + width - linksW - whatX, 1.0f), T::TextMuted);

        const float linkY = midY - awlui::LineHeight(TextRole::Body) * 0.5f;
        awlui::MoveTo(ImVec2(min.x + width - revertW - editW - 16.0f * s, linkY));
        awlui::BeginDisabled(!unit.inPull);
        if (awlui::Button(edit, awlui::ButtonVariant::Link) && context.editUnit) context.editUnit(unit);
        awlui::EndDisabled();
        if (!unit.inPull) awlui::ItemTooltip(L("common.not_in_this_pull"));
        awlui::MoveTo(ImVec2(min.x + width - revertW, linkY));
        if (awlui::Button(revert, awlui::ButtonVariant::Link)) {
            clearKey = unit.key;
            clearByName = unit.byName;
        }
        awlui::MoveTo(ImVec2(min.x, min.y));
        awlui::Reserve(ImVec2(width, rowH));
        awlui::PopId();
    }
    if (!clearKey.empty() && context.appearance) {
        if (clearByName) {
            context.appearance->clearNameGroupOverride(clearKey);
        } else {
            context.appearance->clearGuidOverride(clearKey);
        }
        if (context.appearanceChanged) context.appearanceChanged();
    }
}

// "Older changes by role, class or spec: 3", a Clear them link, and its question
void olderChangesRow(Context& context, float width) {
    static bool asking = false;
    const int older = context.appearance ? context.appearance->olderChangeCount() : 0;
    if (older <= 0) {
        asking = false;
        return;
    }
    const float s = awlui::Scale();
    const float rowH = 36.0f * s;
    const ImVec2 min = awlui::Cursor();
    const std::string text = LF("look.older_fmt", older);
    const float midY = min.y + rowH * 0.5f;
    awlui::TextAt(ImVec2(min.x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, text.c_str(), 0.0f,
                  T::TextSecondary);
    awlui::MoveTo(ImVec2(min.x + awlui::TextWidth(TextRole::Body, text.c_str()) + 14.0f * s,
                         midY - awlui::LineHeight(TextRole::Body) * 0.5f));
    if (awlui::Button(L("look.clear_them"), awlui::ButtonVariant::Link)) asking = true;
    awlui::MoveTo(min);
    awlui::Reserve(ImVec2(width, rowH));
    if (asking) {
        const std::string question = LF("look.clear_them_q_fmt", older);
        const awlui::ConfirmResult answer =
            awlui::InlineConfirm("##clear_older", question.c_str(), L("look.clear_them"), L("btn.keep"), width, 0.0f);
        if (answer == awlui::ConfirmResult::Confirmed) {
            context.appearance->clearOlderChanges();
            if (context.appearanceChanged) context.appearanceChanged();
            asking = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            asking = false;
        }
    }
}

}  // namespace

bool displayRows(Context& context, bool free, float width) {
    const float s = awlui::Scale();
    bool switchToFree = false;
    ActorAppearanceSettings* appearance = context.appearance;
    const RoleDefaults fresh;
    bool appearanceChanged = false;
    bool sceneChanged = false;

    section(L("settings.sec_text"), true, width);
    textSizeRow(width);

    if (appearance) {
        RoleDefaults& roles = appearance->getRoleDefaults();
        section(L("common.units"), false, width);
        {
            awlui::PushId("##players_as");
            awlui::FormRowSpec spec = rowSpec(L("look.players_as"), roles.playerLook != fresh.playerLook);
            spec.hint = L("look.players_as_hint");
            const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
            if (frame.reverted) {
                roles.playerLook = fresh.playerLook;
                appearanceChanged = true;
            }
            const char* looks[2] = {L("look.role_shapes"), L("look.spec_icons")};
            int look = roles.playerLook == PlayerLook::SpecIcons ? 1 : 0;
            awlui::BeginRowValue(frame);
            if (awlui::SegmentedChoice("##look", looks, 2, &look)) {
                roles.playerLook = look == 1 ? PlayerLook::SpecIcons : PlayerLook::RoleShapes;
                appearanceChanged = true;
            }
            awlui::EndRowValue();
            awlui::PopId();
        }
        {
            awlui::PushId("##enemies_as");
            awlui::FormRowSpec spec = rowSpec(L("look.enemies_as"), roles.enemyLook != fresh.enemyLook);
            spec.hint = L("look.enemies_as_hint");
            const awlui::FormRowFrame frame = awlui::FormRow(spec, width);
            if (frame.reverted) {
                roles.enemyLook = fresh.enemyLook;
                appearanceChanged = true;
            }
            const char* looks[2] = {L("look.enemies_plain"), L("look.enemies_in_game")};
            int look = roles.enemyLook == EnemyLook::InGame ? 1 : 0;
            awlui::BeginRowValue(frame);
            if (awlui::SegmentedChoice("##look", looks, 2, &look)) {
                roles.enemyLook = look == 1 ? EnemyLook::InGame : EnemyLook::Plain;
                appearanceChanged = true;
            }
            awlui::EndRowValue();
            awlui::PopId();
        }
        // The role rows only matter while players show their role
        if (roles.playerLook == PlayerLook::RoleShapes) {
            appearanceChanged |= shapeRow(L("common.tanks"), "##tanks", &roles.tankShape, fresh.tankShape, 1, width);
            appearanceChanged |=
                shapeRow(L("common.healers"), "##healers", &roles.healerShape, fresh.healerShape, 1, width);
            appearanceChanged |=
                shapeRow(L("common.melee"), "##melee", &roles.meleeDPSShape, fresh.meleeDPSShape, 1, width);
            appearanceChanged |=
                shapeRow(L("common.ranged"), "##ranged", &roles.rangedDPSShape, fresh.rangedDPSShape, 1, width);
        }
        awlui::SliderSpec size;
        size.lo = kUnitSizeMin;
        size.hi = kUnitSizeMax;
        size.step = 0.1f;
        size.fmt = kTimesFormat;
        appearanceChanged |= sliderRow(L("look.unit_size"), "##unit_size", &roles.defaultScale, fresh.defaultScale,
                                       size, 0, width, nullptr, L("look.unit_size_help"));
    }

    if (context.camera) {
        CameraSettings& camera = *context.camera;
        const CameraSettings freshCamera;
        section(L("common.camera"), false, width);
        // Kept as 0.05..1, shown as 5..100%
        float pan = camera.panSensitivity * 100.0f;
        awlui::SliderSpec panSpec;
        panSpec.lo = 5.0f;
        panSpec.hi = 100.0f;
        panSpec.step = 5.0f;
        panSpec.fmt = "%.0f%%";
        if (sliderRow(L("camera.pan_speed"), "##pan", &pan, freshCamera.panSensitivity * 100.0f, panSpec, 0, width)) {
            camera.panSensitivity = std::clamp(pan / 100.0f, 0.05f, 1.0f);
            sceneChanged = true;
        }
        float follow = std::round(camera.followSpeed);
        awlui::SliderSpec followSpec;
        followSpec.lo = 1.0f;
        followSpec.hi = 10.0f;
        followSpec.step = 1.0f;
        followSpec.fmt = "%.0f";
        if (sliderRow(L("camera.follow_speed"), "##follow", &follow, freshCamera.followSpeed, followSpec, 0, width,
                      L("camera.follow_speed_hint"))) {
            camera.followSpeed = std::round(follow);
            sceneChanged = true;
        }
    }

    {
        section(L("facts.sec_abilities"), false, width);
        bool icons = NoteIconOverlay::shown();
        if (toggleRow(L("facts.note_icons"), "##note_icons", &icons, true, width, L("facts.note_icons_hint"))) {
            NoteIconOverlay::setShown(icons);
        }
    }

    if (free && appearance) {
        RoleDefaults& roles = appearance->getRoleDefaults();
        section(L("look.sec_others"), false, width);
        appearanceChanged |=
            shapeRow(L("look.enemies"), "##enemies", &roles.creatureShape, fresh.creatureShape, 0, width);
        appearanceChanged |= shapeRow(L("common.pets"), "##pets", &roles.petShape, fresh.petShape, 0, width);
        appearanceChanged |=
            shapeRow(L("look.vehicles"), "##vehicles", &roles.vehicleShape, fresh.vehicleShape, 0, width);

        // Class colours: one row, one tag, and Use the default puts back all 13
        section(L("look.sec_class_colours"), false, width);
        {
            awlui::PushId("##class_colours");
            const awlui::FormRowFrame frame =
                awlui::FormRow(rowSpec(L("common.classes"), appearance->classColourCount() > 0), width);
            if (frame.reverted) {
                appearance->clearClassColours();
                appearanceChanged = true;
            }
            ColourPresets presets(appearance);
            const float swatch = T::SwatchSize * s;
            float x = frame.value.x;
            for (int i = 0; i < 13; ++i) {
                awlui::PushId(i);
                const ClassEntry& entry = kClasses[i];
                const ImVec4 gameColour(entry.colour.rf(), entry.colour.gf(), entry.colour.bf(), 1.0f);
                float r = 0.0f;
                float g = 0.0f;
                float b = 0.0f;
                const bool own = appearance->classColour(entry.key, r, g, b);
                ImVec4 colour = own ? ImVec4(r, g, b, 1.0f) : gameColour;
                awlui::ColourSwatchSpec spec;
                presets.apply(spec);
                spec.defaultColour = &gameColour;
                spec.defaultLabel = L("common.use_default");
                spec.tooltip = parser::getWowClassName(entry.wowClass);
                awlui::MoveTo(ImVec2(x, frame.value.y - swatch * 0.5f));
                if (i == 0) awlui::BeginRowValue(frame, swatch);
                const awlui::ColourSwatchResult result = awlui::ColourSwatch("##class", &colour, spec);
                if (i == 0) {
                    // The revert link follows the first swatch in the tab order
                    awlui::EndRowValue();
                }
                if (result.reset) {
                    appearance->clearClassColour(entry.key);
                    appearanceChanged = true;
                } else if (result.changed) {
                    appearance->setClassColour(entry.key, colour.x, colour.y, colour.z);
                    appearanceChanged = true;
                }
                appearanceChanged |= presets.keep(result);
                x += swatch + 6.0f * s;
                awlui::PopId();
            }
            awlui::MoveTo(ImVec2(frame.min.x, frame.max.y));
            awlui::PopId();
        }

        section(L("look.sec_models"), false, width);
        {
            const std::string detail = LF("look.models_count_fmt", context.modelCount);
            awlui::PathRowSpec path;
            path.label = L("common.models_folder");
            path.path = context.modelsFolder.c_str();
            path.detail = detail.c_str();
            path.buttonLabel = L("common.open_folder");
            if (awlui::PathRow("##models_folder", path, width) && !context.modelsFolder.empty()) {
                BrowserHelper::openUrl(context.modelsFolder);
            }
        }
    }

    if (appearance) {
        // Shown in both layouts: they keep applying whichever one is up
        if (appearance->olderChangeCount() > 0) {
            awlui::Gap(kSectionGap * s);
            olderChangesRow(context, width);
        }
        if (!context.changedUnits.empty()) {
            const std::string count = std::to_string(context.changedUnits.size());
            section(L("look.sec_changed"), false, width, count.c_str());
            changedUnitRows(context, width);
        }
    }

    // In Beginner, what Free adds and the way there
    if (!free) {
        awlui::Gap(16.0f * s);
        const ImVec2 at = awlui::Cursor();
        const char* note = L("settings.free_more");
        const char* link = L("settings.switch_free");
        const float linkW = awlui::ButtonWidth(link, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
        const float noteRoom = std::max(width - linkW - 12.0f * s, 40.0f * s);
        const float noteH =
            awlui::Paragraph(TextRole::Caption, note, noteRoom, awlui::LineHeight(TextRole::Caption), T::TextMuted);
        const float lineMid = at.y + awlui::LineHeight(TextRole::Caption) * 0.5f;
        const float noteW = std::min(awlui::TextWidth(TextRole::Caption, note), noteRoom);
        awlui::MoveTo(ImVec2(at.x + noteW + 12.0f * s, lineMid - awlui::LineHeight(TextRole::Body) * 0.5f));
        if (awlui::Button(link, awlui::ButtonVariant::Link)) switchToFree = true;
        awlui::MoveTo(ImVec2(at.x, at.y + std::max(noteH, awlui::LineHeight(TextRole::Body))));
        awlui::Gap(12.0f * s);
    }

    if (appearanceChanged && context.appearanceChanged) context.appearanceChanged();
    if (sceneChanged && context.sceneChanged) context.sceneChanged();
    return switchToFree;
}

// --- Nameplates ------------------------------------------------------------------------

void nameplateRows(Context& context, bool free, float width) {
    const float s = awlui::Scale();
    bool changed = false;
    if (context.nameplates) {
        NameplateSettings& n = *context.nameplates;
        const NameplateSettings fresh;
        section(L("nameplates.sec_over"), true, width);
        changed |= toggleRow(L("common.names"), "##names", &n.showNameplates, fresh.showNameplates, width);
        changed |= toggleRow(L("nameplates.health"), "##health", &n.showHealthBars, fresh.showHealthBars, width);
        changed |= toggleRow(L("nameplates.auras"), "##auras", &n.showAuras, fresh.showAuras, width,
                             L("nameplates.auras_hint"));
        awlui::SliderSpec px;
        px.step = 2.0f;
        px.fmt = "%.0f px";
        if (free && n.showAuras) {
            px.lo = 16.0f;
            px.hi = 48.0f;
            changed |= sliderRow(L("nameplates.icon_size"), "##aura_size", &n.auraIconSize, fresh.auraIconSize, px, 1,
                                 width);
        }
        changed |= toggleRow(L("common.last_cast"), "##last_cast", &n.showLastCast, fresh.showLastCast, width);
        if (free && n.showLastCast) {
            px.lo = 16.0f;
            px.hi = 32.0f;
            changed |= sliderRow(L("nameplates.icon_size"), "##cast_size", &n.lastCastIconSize, fresh.lastCastIconSize,
                                 px, 1, width);
        }
        if (free) {
            section(L("common.names"), false, width);
            awlui::SliderSpec times;
            times.lo = 0.5f;
            times.hi = 2.0f;
            times.step = 0.1f;
            times.fmt = kTimesFormat;
            changed |= sliderRow(L("nameplates.player_names"), "##player_names", &n.playerSettings.fontScale,
                                 fresh.playerSettings.fontScale, times, 0, width);
            changed |= sliderRow(L("nameplates.other_names"), "##other_names", &n.otherSettings.fontScale,
                                 fresh.otherSettings.fontScale, times, 0, width);
            // One length for every name over the scene
            awlui::PushId("##name_length");
            const int freshLength = fresh.playerSettings.maxNameLength;
            const awlui::FormRowFrame frame =
                awlui::FormRow(rowSpec(L("nameplates.name_length"), n.playerSettings.maxNameLength != freshLength),
                               width);
            int32_t length = n.playerSettings.maxNameLength;
            if (frame.reverted) {
                length = freshLength;
                changed = true;
            }
            awlui::NumberSpec number;
            number.lo = 0;
            number.hi = 20;
            number.zeroLabel = L("nameplates.full");
            number.suffix = L("nameplates.letters");
            awlui::BeginRowValue(frame);
            changed |= awlui::NumberField("##length", &length, number, 150.0f * s);
            awlui::EndRowValue();
            n.playerSettings.maxNameLength = std::clamp(static_cast<int>(length), 0, 20);
            n.otherSettings.maxNameLength = n.playerSettings.maxNameLength;
            awlui::PopId();
        }
    }

    if (context.facing) {
        FacingIndicatorSettings& f = *context.facing;
        const FacingIndicatorSettings fresh;
        section(L("common.facing_cone"), false, width);
        changed |= toggleRow(L("common.facing_cone"), "##facing", &f.enabled, fresh.enabled, width, L("facing.hint"));
        if (f.enabled) {
            awlui::SliderSpec yards;
            yards.lo = 0.5f;
            yards.hi = 5.0f;
            yards.step = 0.5f;
            yards.fmt = "%.1f yd";
            changed |= sliderRow(L("common.size"), "##facing_size", &f.size, fresh.size, yards, 1, width);

            awlui::PushId("##facing_colour");
            const awlui::FormRowFrame frame = awlui::FormRow(rowSpec(L("common.colour"), f.color != fresh.color, 1),
                                                             width);
            if (frame.reverted) {
                f.color = fresh.color;
                changed = true;
            }
            ColourPresets presets(context.appearance);
            const ImVec4 freshColour(fresh.color[0], fresh.color[1], fresh.color[2], 1.0f);
            ImVec4 colour(f.color[0], f.color[1], f.color[2], 1.0f);
            awlui::ColourSwatchSpec spec;
            presets.apply(spec);
            spec.defaultColour = &freshColour;
            spec.defaultLabel = L("common.use_default");
            awlui::BeginRowValue(frame, T::SwatchSize * s);
            const awlui::ColourSwatchResult result = awlui::ColourSwatch("##colour", &colour, spec);
            awlui::EndRowValue();
            if (result.changed || result.reset) {
                f.color = {colour.x, colour.y, colour.z};
                changed = true;
            }
            if (presets.keep(result) && context.appearanceChanged) context.appearanceChanged();
            awlui::PopId();
        }
    }
    if (changed && context.sceneChanged) context.sceneChanged();
}

// --- Backup -------------------------------------------------------------------------------

namespace {

// When the last save finished, for the two seconds "Saved" shows
double gSavedAt = -10.0;
bool gAskingLoad = false;
std::function<std::string()> gLayoutFigure;

std::string todayIso() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &now);
    char text[16];
    std::strftime(text, sizeof(text), "%Y-%m-%d", &tm);
    return text;
}

// One category's line: a check, its name, and a figure at the right
bool categoryLine(const char* id, const char* name, bool ticked, const char* figure, ImVec4 figureColour,
                  bool smallFigure, float width) {
    const float s = awlui::Scale();
    awlui::LedgerLineSpec line;
    line.text = name;
    line.checked = &ticked;
    const char* figures[1] = {figure ? figure : ""};
    const bool smallFigures[1] = {smallFigure};
    const ImVec4 colours[1] = {figureColour};
    line.figures = figures;
    line.smallFigures = smallFigures;
    line.figureColours = colours;
    awlui::FigureColumn column;
    column.width = std::min(220.0f * s, width * 0.4f);
    const awlui::LedgerLineResult result = awlui::LedgerLine(id, line, &column, 1, width, 30.0f * s);
    return result.checkToggled || result.clicked;
}

std::string changesFigure(int changes) {
    if (changes < 0) return std::string();
    if (changes == 0) return L("common.defaults");
    if (changes == 1) return L("backup.change_one");
    return LF("backup.changes_fmt", changes);
}

// A Secondary button with a hint beside it; true when pressed
bool buttonWithHint(const char* id, const char* label, const char* hint, bool enabled, const char* disabledTip) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    awlui::PushId(id);
    awlui::BeginDisabled(!enabled);
    const bool pressed = awlui::Button(label, awlui::ButtonVariant::Secondary);
    awlui::EndDisabled();
    if (!enabled && disabledTip) awlui::ItemTooltip(disabledTip);
    awlui::PopId();
    const float w = awlui::ButtonWidth(label);
    if (hint) {
        awlui::TextAt(ImVec2(at.x + w + 12.0f * s,
                             at.y + (T::ControlHeight * s - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                      TextRole::Caption, hint, 0.0f, T::TextMuted);
    }
    awlui::MoveTo(ImVec2(at.x, at.y + T::ControlHeight * s));
    return pressed;
}

}  // namespace

void setLayoutFigure(std::function<std::string()> figure) {
    gLayoutFigure = std::move(figure);
}

void leaveBackup() {
    SettingsBackup::instance().forgetSaved();
    gAskingLoad = false;
}

void backupRows(float width, BackupPlace place) {
    const float s = awlui::Scale();
    SettingsBackup& backup = SettingsBackup::instance();

    // --- Save
    if (place == BackupPlace::Replay) section(L("backup.sec_save"), true, width);
    for (int i = 0; i < settings_backup::kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        std::string figure;
        ImVec4 colour = T::TextMuted;
        if (category == Category::Layout && gLayoutFigure) {
            figure = gLayoutFigure();
        } else {
            const int changes = backup.changes(category);
            figure = changesFigure(changes);
            if (changes == 0) colour = T::TextDisabled;
        }
        awlui::PushId(i);
        if (categoryLine("##save", L(settings_backup::nameKey(category)), backup.saveTicked(category), figure.c_str(),
                         colour, true, width)) {
            backup.setSaveTicked(category, !backup.saveTicked(category));
        }
        awlui::PopId();
    }
    awlui::Gap(10.0f * s);
    {
        const ImVec2 at = awlui::Cursor();
        const bool any = backup.saveTickedCount() > 0;
        if (buttonWithHint("##save_file", L("backup.save"), awlui::Now() - gSavedAt < 2.0 ? nullptr : L("backup.save_hint"),
                           any, L("backup.save_none_tip"))) {
            const std::string name = LF("backup.file_name_fmt", todayIso().c_str()) + ".json";
            const std::string path = FileDialog::saveSettingsFile(L("backup.save"), awow::settingsBackupFolder(), name);
            if (!path.empty() && backup.save(path, nullptr)) gSavedAt = awlui::Now();
        }
        const float buttonW = awlui::ButtonWidth(L("backup.save"));
        const ImVec2 after = awlui::Cursor();
        // "Saved" with a check for two seconds, then the file and its folder
        if (awlui::Now() - gSavedAt < 2.0) {
            awlui::KeepAnimating();
            const float icon = 14.0f * s;
            const float x = at.x + buttonW + 12.0f * s;
            const float midY = at.y + T::ControlHeight * s * 0.5f;
            awlui::DrawIcon(awlui::icons::Check, ImVec2(x, midY - icon * 0.5f), icon, T::Success);
            awlui::TextAt(ImVec2(x + icon + 6.0f * s, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                          L("backup.saved"), 0.0f, T::Success);
        }
        if (!backup.savedPath().empty()) {
            awlui::Gap(6.0f * s);
            const ImVec2 lineAt = awlui::Cursor();
            const char* show = L("common.show_in_folder");
            const float showW = awlui::ButtonWidth(show, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
            bool cut = false;
            const char* tail = awlui::PathTail(backup.savedPath().c_str(), width - showW - 16.0f * s, &cut);
            const float midY = lineAt.y + T::ControlHeight * s * 0.5f;
            awlui::TextAt(ImVec2(lineAt.x, midY - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
                          cut ? (std::string("\xE2\x80\xA6") + tail).c_str() : tail, 0.0f, T::TextSecondary);
            awlui::MoveTo(ImVec2(lineAt.x + width - showW, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
            if (awlui::Button(show, awlui::ButtonVariant::Link)) BrowserHelper::showInFolder(backup.savedPath());
            awlui::MoveTo(ImVec2(lineAt.x, lineAt.y + T::ControlHeight * s));
        } else if (!backup.saveError().empty()) {
            awlui::Gap(6.0f * s);
            const std::string error = LF("backup.err_save_fmt", backup.saveError().c_str());
            awlui::TextIn(TextRole::Caption, T::Danger, error.c_str(), true);
        } else {
            awlui::MoveTo(after);
        }
    }

    // --- Load
    section(L("common.load"), false, width);
    if (!backup.hasFile()) {
        if (buttonWithHint("##choose", L("backup.choose"), L("backup.choose_hint"), true, nullptr)) {
            const std::string path = FileDialog::openSettingsFile(L("backup.choose"), awow::settingsBackupFolder());
            if (!path.empty()) {
                backup.choose(path);
                gAskingLoad = false;
            }
        }
        return;
    }

    // The file: where it is, when it was saved and how much of it there is
    std::string detail;
    ImVec4 detailColour = T::TextMuted;
    switch (backup.problem()) {
        case SettingsBackup::FileProblem::NotSettings:
            detail = L("backup.err_not_settings");
            detailColour = T::Danger;
            break;
        case SettingsBackup::FileProblem::Newer:
            detail = LF("backup.err_newer_fmt", backup.fileAppVersion().empty() ? "?" : backup.fileAppVersion().c_str());
            detailColour = T::Danger;
            break;
        case SettingsBackup::FileProblem::None: {
            const std::string day = backup.fileSavedAt().empty()
                                        ? std::string("?")
                                        : settings_backup::displayDate(backup.fileSavedAt(), L("backup.date_format"));
            detail = LF("backup.file_detail_fmt", day.c_str(), backup.inFileCount(), settings_backup::kCategoryCount);
            break;
        }
    }
    awlui::PathRowSpec path;
    path.path = backup.chosenPath().c_str();
    path.detail = detail.c_str();
    path.detailColour = detailColour;
    path.buttonLabel = L("backup.choose_another");
    path.labelWidth = 1.0f;
    if (awlui::PathRow("##chosen", path, width)) {
        const std::string picked = FileDialog::openSettingsFile(L("backup.choose"), awow::settingsBackupFolder());
        if (!picked.empty()) {
            backup.choose(picked);
            gAskingLoad = false;
        }
    }
    if (backup.problem() != SettingsBackup::FileProblem::None) return;

    awlui::Gap(4.0f * s);
    for (int i = 0; i < settings_backup::kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        const bool inFile = backup.inFile(category);
        const char* figure = nullptr;
        if (!inFile) {
            figure = L("backup.not_in_file");
        } else if (backup.changes(category) > 0) {
            figure = L("backup.replaces");
        }
        awlui::PushId(100 + i);
        awlui::BeginDisabled(!inFile);
        if (categoryLine("##load", L(settings_backup::nameKey(category)), inFile && backup.loadTicked(category),
                         figure, T::TextMuted, false, width) &&
            inFile) {
            backup.setLoadTicked(category, !backup.loadTicked(category));
            gAskingLoad = false;
        }
        awlui::EndDisabled();
        awlui::PopId();
    }
    awlui::Gap(10.0f * s);
    const int ticked = backup.loadTickedCount();
    const std::string loadLabel = ticked == 1 ? std::string(L("backup.load_one")) : LF("backup.load_fmt", ticked);
    const auto doLoad = [&backup]() {
        backup.load();
        gAskingLoad = false;
    };
    awlui::PushId("##load_button");
    awlui::BeginDisabled(ticked == 0);
    const bool loadPressed = awlui::Button(loadLabel.c_str(), awlui::ButtonVariant::Secondary);
    awlui::EndDisabled();
    awlui::PopId();
    if (loadPressed) {
        // Ask first when it would overwrite what the user changed
        if (backup.replacedChanges() > 0) {
            gAskingLoad = true;
        } else {
            doLoad();
        }
    }
    if (gAskingLoad) {
        awlui::Gap(6.0f * s);
        const std::string question = LF("backup.load_q_fmt", backup.replacedChanges());
        const awlui::ConfirmResult answer = awlui::InlineConfirm("##load_q", question.c_str(), L("common.load"),
                                                                 L("backup.keep_mine"), width, 0.0f);
        if (answer == awlui::ConfirmResult::Confirmed) doLoad();
        if (answer == awlui::ConfirmResult::Cancelled) gAskingLoad = false;
    }
    if (backup.loaded()) {
        awlui::Gap(8.0f * s);
        const auto& result = backup.lastLoad();
        const std::string file = awlui::format::fileName(backup.chosenPath());
        if (result.failed.empty()) {
            awlui::StatusNote(awlui::Status::Success, LF("backup.loaded_fmt", result.loaded, file.c_str()).c_str());
        } else {
            std::string names;
            for (const Category category : result.failed) {
                if (!names.empty()) names += ", ";
                names += L(settings_backup::nameKey(category));
            }
            awlui::StatusNote(awlui::Status::Warning, LF("backup.err_part_fmt", names.c_str()).c_str());
        }
    }
}

}  // namespace settings_ui
