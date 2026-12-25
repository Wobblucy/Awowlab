#include "UI/UnitLookSheet.h"

#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Color/ActorColorGenerator.h"
#include "Core/LocalizationManager.h"
#include "Core/ReplayLayout.h"
#include "Geometry/CustomShapeRegistry.h"
#include "Parser/SpecializationColors.h"
#include "Parser/WowClass.h"
#include "UI/ActorAppearanceSettings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr float kLabelWidth = 104.0f;
constexpr float kPadding = 12.0f;
constexpr float kShapeCell = 26.0f;
constexpr float kLabelLine = 36.0f;
constexpr const char* kTimesFormat = "%.1f\xC3\x97";

// The glyph of a shape at a place, for the header
template <int Kind>
void lookIcon(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    awlui::ActorShapeGlyphFn(draw, ImVec2(topLeft.x + size * 0.5f, topLeft.y + size * 0.5f), size, Kind, colour);
}
constexpr awlui::IconFn kLookIcons[12] = {lookIcon<0>, lookIcon<1>, lookIcon<2>, lookIcon<3>, lookIcon<4>,  lookIcon<5>,
                                          lookIcon<6>, lookIcon<7>, lookIcon<8>, lookIcon<9>, lookIcon<10>, lookIcon<11>};

std::string timesText(float value) {
    char text[32];
    std::snprintf(text, sizeof(text), kTimesFormat, value);
    return text;
}

const char* roleNameKey(ActorRole role) {
    switch (role) {
        case ActorRole::Tank: return "common.tank";
        case ActorRole::Healer: return "common.healer";
        case ActorRole::MeleeDPS: return "common.melee";
        case ActorRole::RangedDPS: return "common.ranged";
        default: return "look.role_unknown";
    }
}

// What a change holds, as the list says it: "Colour, size"
std::string whatChanged(const AppearanceOverride& change) {
    std::string text;
    const auto add = [&text](const char* key) {
        if (!text.empty()) text += ", ";
        text += L(key);
    };
    if (change.customShapeName && !change.customShapeName->empty()) add("look.what_model");
    if (change.shape) add("look.what_shape");
    if (change.r) add("look.what_colour");
    if (change.scale) add("look.what_size");
    if (change.rotationX || change.rotationY || change.rotationZ) add("look.what_turn");
    if (!text.empty() && std::islower(static_cast<unsigned char>(text[0]))) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

}  // namespace

std::vector<settings_ui::ChangedUnit> changedUnits(const ActorAppearanceSettings& appearance,
                                                   const ActorColorGenerator* colours) {
    std::vector<settings_ui::ChangedUnit> units;
    for (const auto& [guid, change] : appearance.getAllGuidOverrides()) {
        settings_ui::ChangedUnit unit;
        unit.key = guid;
        unit.isPlayer = guid.starts_with("Player-");
        const ActorType* type = colours ? colours->getActorType(guid) : nullptr;
        unit.inPull = type != nullptr;
        std::string name = colours ? std::string(colours->getActorName(guid)) : std::string();
        if (name.empty()) name = change.unitName;
        if (name.empty()) name = guid;
        unit.name = unit.isPlayer ? awlui::format::playerName(name) : name;
        const uint16_t specId = colours ? colours->getSpecId(guid) : 0;
        if (change.r && change.g && change.b) {
            unit.colour = ImVec4(*change.r, *change.g, *change.b, 1.0f);
        } else if (specId != 0) {
            const parser::ClassColor c = parser::getColorFromSpecId(specId);
            unit.colour = ImVec4(c.rf(), c.gf(), c.bf(), 1.0f);
        } else if (unit.inPull) {
            const ActorColor c = colours->getCachedColor(guid);
            unit.colour = ImVec4(c.r, c.g, c.b, 1.0f);
        } else {
            unit.colour = T::TextSecondary;
        }
        unit.shape = static_cast<int>(change.shape.value_or(unit.isPlayer ? appearance.playerDefaultShape(specId)
                                                                         : appearance.getRoleDefaults().creatureShape));
        unit.what = whatChanged(change);
        units.push_back(std::move(unit));
    }
    for (const auto& [name, change] : appearance.getAllNameGroupOverrides()) {
        settings_ui::ChangedUnit unit;
        unit.key = name;
        unit.byName = true;
        unit.name = name;
        const auto* guids = colours ? colours->getGuidsForName(name) : nullptr;
        unit.inPull = guids && !guids->empty();
        if (change.r && change.g && change.b) {
            unit.colour = ImVec4(*change.r, *change.g, *change.b, 1.0f);
        } else if (colours) {
            const ActorColor c = colours->getColorForName(name);
            unit.colour = ImVec4(c.r, c.g, c.b, 1.0f);
        }
        unit.shape = static_cast<int>(change.shape.value_or(appearance.getRoleDefaults().creatureShape));
        unit.what = whatChanged(change);
        units.push_back(std::move(unit));
    }
    std::sort(units.begin(), units.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    return units;
}

void UnitLookSheet::open(const std::string& guid) {
    open_ = true;
    justOpened_ = true;
    guid_ = guid;
    name_.clear();
    contentHeight_ = 0.0f;
}

void UnitLookSheet::close() {
    open_ = false;
}

void UnitLookSheet::render(const Inputs& in) {
    if (!open_ || !in.appearance) return;
    ActorAppearanceSettings& appearance = *in.appearance;
    const ActorColorGenerator* colours = in.colours;

    // What the unit is
    const ActorType* typeSeen = colours ? colours->getActorType(guid_) : nullptr;
    const ActorType type = typeSeen ? *typeSeen : (guid_.starts_with("Player-") ? ActorType::Player : ActorType::Creature);
    const bool isPlayer = type == ActorType::Player;
    const UnitFlags* flags = colours ? colours->getActorFlags(guid_) : nullptr;
    const UnitReaction reaction = flags ? flags->reaction : UnitReaction::Hostile;
    const std::string rawName = colours ? std::string(colours->getActorName(guid_)) : std::string();
    if (!rawName.empty()) name_ = isPlayer ? awlui::format::playerName(rawName) : rawName;
    if (name_.empty()) {
        if (const AppearanceOverride* own = appearance.getGuidOverride(guid_)) name_ = own->unitName;
    }
    const std::string shownName = name_.empty() ? guid_ : name_;
    const uint16_t specId = colours ? colours->getSpecId(guid_) : 0;

    const bool bringToFront = justOpened_;
    if (justOpened_) {
        justOpened_ = false;
        onlyThisOne_ = !isPlayer && appearance.hasGuidOverride(guid_);
        // The models folder, read again each time the sheet opens
        modelNames_.clear();
        if (in.models) {
            in.models->scanDirectory(in.modelsFolder);
            modelNames_ = in.models->folderModelNames();
        }
    }

    // Where changes go: this unit by GUID (players, and Only this one), or
    // every unit of its name
    const bool byName = !isPlayer && !(in.free && onlyThisOne_) && !rawName.empty();
    AppearanceOverride edit;
    if (const AppearanceOverride* now = byName ? appearance.getNameGroupOverride(rawName) : appearance.getGuidOverride(guid_)) {
        edit = *now;
    }
    const AppearanceOverride before = edit;

    ActorColor base{};
    if (colours) {
        base = type == ActorType::Creature && reaction != UnitReaction::Friendly && !rawName.empty()
                   ? colours->getColorForName(rawName)
                   : colours->getCachedColor(guid_);
    }
    const ResolvedAppearance inherited =
        appearance.resolveInherited(guid_, rawName, type, reaction, specId, base.r, base.g, base.b, byName);
    const ResolvedAppearance current =
        appearance.resolveAppearance(guid_, rawName, type, reaction, specId, base.r, base.g, base.b);

    replay::ReplayLayout::SheetSpec sheet;
    sheet.key = "look";
    sheet.title = L("look.title");
    sheet.preferredWidth = 640.0f;
    sheet.minWidth = 560.0f;
    sheet.open = &open_;
    sheet.height = contentHeight_;
    auto& layout = replay::ReplayLayout::instance();
    if (bringToFront) layout.focusNextPanel();
    const awlui::ToolWindowFrame frame = layout.beginSheet(sheet);
    if (!frame.shown) {
        layout.endSheet();
        return;
    }
    if (awlui::WindowFocused() && !awlui::AnyMenuOpen() && awlui::KeyPressed(ImGuiKey_Escape, false)) open_ = false;

    const float s = awlui::Scale();
    const float pad = kPadding * s;
    const float width = std::max(frame.max.x - frame.min.x - pad * 2.0f, 1.0f);
    const float labelW = kLabelWidth * s;
    const float x0 = frame.min.x + pad;
    // The rows scroll when they don't fit: a Free sheet keeps the size it was given
    awlui::MoveTo(frame.min);
    awlui::BeginArea("##look_body", ImVec2(frame.max.x - frame.min.x, std::max(frame.max.y - frame.min.y, 1.0f)),
                     ImVec2(0.0f, 0.0f), true);
    const float top = awlui::Cursor().y + pad * 0.5f;   // moves as the area scrolls
    awlui::MoveTo(ImVec2(x0, top));

    // --- The head: the shape in its colour, the name, what it is
    const ImVec4 colour(current.r, current.g, current.b, 1.0f);
    {
        const float headH = 34.0f * s;
        const float midY = top + headH * 0.5f;
        const float icon = 24.0f * s;
        const int shape = current.isCustomShape() ? 0 : std::clamp(static_cast<int>(current.shape), 0, 11);
        awlui::DrawIcon(kLookIcons[shape], ImVec2(x0, midY - icon * 0.5f), icon, colour);
        const char* useDefaults = L("common.use_the_defaults");
        const float linkW = awlui::ButtonWidth(useDefaults, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
        const float nameX = x0 + icon + 10.0f * s;
        const float nameRoom = std::max(width - (nameX - x0) - linkW - 220.0f * s, 60.0f * s);
        const ImVec4 nameColour = isPlayer ? T::ClassTextColour(colour) : T::TextPrimary;
        awlui::TextAt(ImVec2(nameX, midY - awlui::LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading,
                      shownName.c_str(), nameRoom, nameColour);
        std::string detail;
        if (isPlayer && specId != 0) {
            detail = std::string(parser::getSpecName(specId)) + " " +
                     parser::getWowClassName(parser::getClassFromSpecId(specId)) + " \xC2\xB7 " +
                     L(roleNameKey(ActorAppearanceSettings::getRoleFromSpecId(specId)));
        } else if (type == ActorType::Pet) {
            detail = L("common.pet");
        } else if (!isPlayer) {
            const auto* guids = colours && !rawName.empty() ? colours->getGuidsForName(rawName) : nullptr;
            const int count = guids ? static_cast<int>(guids->size()) : 1;
            detail = LF("look.enemy_count_fmt", count);
        }
        if (in.inScene && !in.inScene(guid_)) {
            if (!detail.empty()) detail += " \xC2\xB7 ";
            detail += L("look.not_in_scene");
        }
        const float detailX = nameX + std::min(awlui::TextWidth(TextRole::Subheading, shownName.c_str()), nameRoom) +
                              10.0f * s;
        awlui::TextAt(ImVec2(detailX, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, detail.c_str(),
                      std::max(x0 + width - linkW - 16.0f * s - detailX, 1.0f), T::TextMuted);
        awlui::MoveTo(ImVec2(x0 + width - linkW, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
        const bool any = edit.hasAnyOverride();
        awlui::BeginDisabled(!any);
        if (awlui::Button(useDefaults, awlui::ButtonVariant::Link)) edit.clear();
        awlui::EndDisabled();
        awlui::MoveTo(ImVec2(x0, top + headH));
        awlui::LineH(ImVec2(x0, top + headH), width, T::BorderSubtle);
        awlui::Gap(4.0f * s);
    }

    // A unit with a look of its own in Beginner, made in Free: never hidden
    if (!in.free && !isPlayer && appearance.hasGuidOverride(guid_)) {
        const ImVec2 at = awlui::Cursor();
        const char* note = L("look.own_look_free");
        const float midY = at.y + 18.0f * s;
        awlui::TextAt(ImVec2(at.x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, note, 0.0f,
                      T::TextSecondary);
        awlui::MoveTo(ImVec2(at.x + awlui::TextWidth(TextRole::Body, note) + 12.0f * s,
                             midY - awlui::LineHeight(TextRole::Body) * 0.5f));
        if (awlui::Button(L("look.use_kind"), awlui::ButtonVariant::Link)) {
            appearance.clearGuidOverride(guid_);
            if (in.changed) in.changed();
        }
        awlui::MoveTo(ImVec2(at.x, at.y + 36.0f * s));
    }

    const auto rowSpec = [&](const char* label, bool yours) {
        awlui::FormRowSpec spec;
        spec.label = label;
        spec.labelWidth = labelW;
        spec.height = 40.0f * s;
        if (yours) {
            spec.source = L("settings.yours");
            spec.sourceIsUser = true;
            spec.revertLabel = L("common.use_the_default");
        }
        return spec;
    };

    // --- Applies to (Free, not players)
    if (in.free && !isPlayer && !rawName.empty()) {
        awlui::PushId("##applies");
        const awlui::FormRowFrame row = awlui::FormRow(rowSpec(L("look.applies"), false), width);
        const std::string every = LF("look.every_fmt", rawName.c_str());
        const char* choices[2] = {every.c_str(), L("look.only_this")};
        int choice = onlyThisOne_ ? 1 : 0;
        awlui::BeginRowValue(row);
        if (awlui::SegmentedChoice("##applies_choice", choices, 2, &choice)) {
            // Back to every unit of the name: this one follows its kind again
            if (choice == 0 && appearance.hasGuidOverride(guid_)) {
                appearance.clearGuidOverride(guid_);
                if (in.changed) in.changed();
            }
            onlyThisOne_ = choice == 1;
        }
        awlui::EndRowValue();
        awlui::PopId();
    }

    // --- Shape: its name on the label line, the cells under it, then where it came from
    const bool modelShown = current.isCustomShape();
    const bool builtInModel = inherited.isCustomShape() && in.models && in.models->isBuiltIn(inherited.customShapeName);
    {
        awlui::PushId("##shape");
        awlui::FormRowSpec spec = rowSpec(L("common.shape"), edit.shape.has_value() && !modelShown);
        spec.height = kLabelLine * s;
        spec.enabled = !modelShown;
        std::string hint;
        if (modelShown) {
            hint = !in.free && builtInModel ? L("look.shape_game_model") : L("look.shape_unused");
        } else if (isPlayer) {
            const ActorRole role = specId ? ActorAppearanceSettings::getRoleFromSpecId(specId) : ActorRole::Unknown;
            hint = LF("look.role_default_fmt", L(roleNameKey(role)),
                      settings_ui::shapeNames()[std::clamp(static_cast<int>(inherited.shape), 0, 11)]);
        } else {
            hint = LF("look.role_default_fmt", L(type == ActorType::Pet ? "common.pets" : "look.enemies"),
                      settings_ui::shapeNames()[std::clamp(static_cast<int>(inherited.shape), 0, 11)]);
        }
        // Two blank lines hold the cells; the hint reads under them
        const std::string note = std::string(" \n \n") + hint;
        spec.hint = note.c_str();
        const awlui::FormRowFrame row = awlui::FormRow(spec, width);
        if (row.reverted) edit.shape.reset();
        const int shown = std::clamp(static_cast<int>(edit.shape.value_or(current.shape)), 0, 11);
        awlui::BeginRowValue(row, awlui::LineHeight(TextRole::Body));
        awlui::TextIn(TextRole::Body, modelShown ? T::TextDisabled : T::TextPrimary, settings_ui::shapeNames()[shown]);
        awlui::EndRowValue();
        awlui::MoveTo(ImVec2(row.value.x, row.value.y + T::ControlHeight * s * 0.5f + T::SpaceXS * s));
        awlui::GlyphRowSpec glyphs;
        glyphs.cell = kShapeCell;
        glyphs.showNames = false;
        glyphs.disabled = modelShown;
        glyphs.wrapWidth = row.max.x - row.value.x;
        int pick = shown;
        if (awlui::GlyphRow("##cells", awlui::ActorShapeGlyphFn, 12, settings_ui::shapeNames(), &pick, glyphs)) {
            edit.shape = static_cast<ActorShape>(pick);
        }
        awlui::MoveTo(ImVec2(row.min.x, row.max.y));
        awlui::PopId();
    }

    // --- Model (Free, not players): a custom model, the game's, or none
    if (in.free && !isPlayer) {
        awlui::PushId("##model");
        std::vector<awlui::ComboItem> items;
        std::vector<std::string> labels;
        labels.reserve(modelNames_.size());
        items.push_back({L("look.model_none")});
        int gameIndex = -1;
        if (builtInModel) {
            awlui::ComboItem game;
            game.label = L("look.model_game");
            game.detail = L("look.built_in");
            gameIndex = static_cast<int>(items.size());
            items.push_back(game);
        }
        awlui::ComboItem caption;
        caption.label = L("look.sec_models");
        caption.caption = true;
        if (!modelNames_.empty()) items.push_back(caption);
        const int firstModel = static_cast<int>(items.size());
        for (const std::string& name : modelNames_) {
            awlui::ComboItem item;
            item.label = name.c_str();
            item.detail = name.c_str();
            items.push_back(item);
        }
        int chosen = 0;
        if (edit.customShapeName && !edit.customShapeName->empty()) {
            const auto it = std::find(modelNames_.begin(), modelNames_.end(), *edit.customShapeName);
            if (it != modelNames_.end()) chosen = firstModel + static_cast<int>(it - modelNames_.begin());
        } else if (builtInModel && !edit.shape) {
            chosen = gameIndex;
        }
        const bool yours = edit.customShapeName.has_value();
        awlui::FormRowSpec spec = rowSpec(L("look.model"), yours);
        const awlui::FormRowFrame row = awlui::FormRow(spec, width);
        if (row.reverted) edit.customShapeName.reset();
        awlui::ComboSpec combo;
        combo.width = std::min(240.0f * s, row.valueWidth);
        awlui::BeginRowValue(row);
        if (awlui::Combo("##model_list", &chosen, items.data(), static_cast<int>(items.size()), combo)) {
            if (chosen == 0) {
                edit.customShapeName.reset();
                // A shape of its own keeps the game's model off
                if (builtInModel) edit.shape = edit.shape.value_or(inherited.shape);
            } else if (chosen == gameIndex) {
                edit.customShapeName.reset();
                edit.shape.reset();
            } else if (chosen >= firstModel) {
                edit.customShapeName = modelNames_[static_cast<size_t>(chosen - firstModel)];
            }
        }
        awlui::EndRowValue();

        // The chosen model's turn and height, shared by every unit using it
        const std::string model = edit.customShapeName.value_or(chosen == gameIndex ? inherited.customShapeName : "");
        if (!model.empty() && in.models) {
            ModelRotation turn = in.models->getModelRotation(model);
            const ModelRotation freshTurn;
            bool turned = false;
            const auto turnRow = [&](const char* label, const char* id, float* value, float fallback, float lo,
                                     float hi, float step, const char* fmt, const char* hint) {
                awlui::PushId(id);
                awlui::FormRowSpec turnSpec = rowSpec(label, std::fabs(*value - fallback) > 0.001f);
                turnSpec.indent = 1;
                turnSpec.labelWidth = labelW;
                turnSpec.hint = hint;
                const awlui::FormRowFrame turnRowFrame = awlui::FormRow(turnSpec, width);
                if (turnRowFrame.reverted) {
                    *value = fallback;
                    turned = true;
                }
                awlui::SliderSpec slider;
                slider.lo = lo;
                slider.hi = hi;
                slider.step = step;
                slider.fmt = fmt;
                slider.width = std::min(300.0f * s, turnRowFrame.valueWidth);
                slider.resetTo = &fallback;
                awlui::BeginRowValue(turnRowFrame);
                turned = awlui::SliderFloat("##turn", value, slider) || turned;
                awlui::EndRowValue();
                awlui::PopId();
            };
            const std::string turnHint = LF("look.model_rows_fmt", model.c_str());
            turnRow(L("look.turn_pitch"), "##pitch", &turn.x, freshTurn.x, -180.0f, 180.0f, 5.0f, "%.0f\xC2\xB0", nullptr);
            turnRow(L("look.turn_yaw"), "##yaw", &turn.z, freshTurn.z, -180.0f, 180.0f, 5.0f, "%.0f\xC2\xB0", nullptr);
            turnRow(L("look.tilt"), "##tilt", &turn.y, freshTurn.y, -180.0f, 180.0f, 5.0f, "%.0f\xC2\xB0", nullptr);
            turnRow(L("common.height"), "##height", &turn.zOffset, freshTurn.zOffset, -2.0f, 2.0f, 0.05f, "%.2f yd",
                    turnHint.c_str());
            if (turned) in.models->setModelRotation(model, turn);
        }
        awlui::PopId();
    }

    // --- Colour
    {
        awlui::PushId("##colour");
        awlui::FormRowSpec spec = rowSpec(L("common.colour"), edit.r.has_value());
        std::string hint;
        if (isPlayer && specId != 0) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            const std::string classKey = ActorAppearanceSettings::getClassFromSpecId(specId);
            hint = appearance.classColour(classKey, r, g, b)
                       ? std::string(L("look.class_colour_yours"))
                       : LF("look.class_colour_fmt", parser::getWowClassName(parser::getClassFromSpecId(specId)));
        } else {
            hint = L("look.enemy_colour");
        }
        spec.hint = hint.c_str();
        const awlui::FormRowFrame row = awlui::FormRow(spec, width);
        if (row.reverted) {
            edit.r.reset();
            edit.g.reset();
            edit.b.reset();
        }
        const ImVec4 inheritedColour(inherited.r, inherited.g, inherited.b, 1.0f);
        ImVec4 value = edit.r ? ImVec4(*edit.r, edit.g.value_or(0.0f), edit.b.value_or(0.0f), 1.0f) : inheritedColour;
        settings_ui::ColourPresets presets(&appearance);
        awlui::ColourSwatchSpec swatch;
        presets.apply(swatch);
        swatch.defaultColour = &inheritedColour;
        swatch.defaultLabel = L("common.use_default");
        awlui::BeginRowValue(row, T::SwatchSize * s);
        const awlui::ColourSwatchResult result = awlui::ColourSwatch("##swatch", &value, swatch);
        awlui::EndRowValue();
        if (result.reset) {
            edit.r.reset();
            edit.g.reset();
            edit.b.reset();
        } else if (result.changed) {
            edit.r = value.x;
            edit.g = value.y;
            edit.b = value.z;
        }
        if (presets.keep(result) && in.changed) in.changed();
        awlui::PopId();
    }

    // --- Size
    {
        awlui::PushId("##size");
        awlui::FormRowSpec spec = rowSpec(L("common.size"), edit.scale.has_value());
        const CreatureSize* known = appearance.getCreatureSize(guid_);
        const float healthScale = appearance.getHealthBasedScale(guid_, type, reaction);
        const std::string hint =
            known ? LF("look.size_game_fmt", known->width, known->height)
            : std::fabs(healthScale - 1.0f) > 0.001f
                ? LF("look.size_health_fmt", timesText(healthScale).c_str())
                : LF("look.size_all_fmt", timesText(appearance.getRoleDefaults().defaultScale).c_str());
        spec.hint = hint.c_str();
        const awlui::FormRowFrame row = awlui::FormRow(spec, width);
        if (row.reverted) edit.scale.reset();
        float size = std::clamp(edit.scale.value_or(inherited.scale / inherited.gameSize), kUnitSizeMin, kUnitSizeMax);
        const float fallback = std::clamp(inherited.scale / inherited.gameSize, kUnitSizeMin, kUnitSizeMax);
        awlui::SliderSpec slider;
        slider.lo = kUnitSizeMin;
        slider.hi = kUnitSizeMax;
        slider.step = 0.1f;
        slider.fmt = kTimesFormat;
        slider.width = std::min(300.0f * s, row.valueWidth);
        slider.resetTo = &fallback;
        awlui::BeginRowValue(row);
        if (awlui::SliderFloat("##size_slider", &size, slider)) edit.scale = size;
        awlui::EndRowValue();
        awlui::PopId();
    }

    // Where it applies
    awlui::Gap(10.0f * s);
    const std::string where = LF("look.every_fight_fmt", (byName ? rawName : shownName).c_str());
    awlui::TextIn(TextRole::Caption, T::TextMuted, where.c_str(), true);
    awlui::Gap(pad);
    // What the rows took, with room for the body's own padding
    contentHeight_ = awlui::Cursor().y - top + pad * 0.5f + 16.0f * s;
    awlui::EndArea();

    // Back into the settings, by name or by GUID
    const bool same = edit.shape == before.shape && edit.customShapeName == before.customShapeName &&
                      edit.r == before.r && edit.g == before.g && edit.b == before.b && edit.scale == before.scale &&
                      edit.rotationX == before.rotationX && edit.rotationY == before.rotationY &&
                      edit.rotationZ == before.rotationZ;
    if (!same) {
        if (byName) {
            appearance.setNameGroupOverride(rawName, edit);
        } else {
            if (isPlayer || edit.unitName.empty()) edit.unitName = rawName;
            appearance.setGuidOverride(guid_, edit);
        }
        if (in.changed) in.changed();
    }
    layout.endSheet();
}
