#include "UI/Replay/SubjectMenu.h"
#include "AnnotationManager.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"

#include <string>

namespace replay {

namespace {

constexpr const char* kSubjectMenuId = "###awl.subjectmenu";

Subject gSubject;
// The unit's name, spec and colour, looked up once when its menu opens
ui::UnitMenuSubject gUnit;
bool gUnitDescribed = false;
// Delete was chosen in a note's menu: the question replaces its last rows
bool gAskingDelete = false;

const char* const kMarkerNameKeys[8] = {"ctx.marker.star",   "ctx.marker.circle", "ctx.marker.diamond",
                                        "ctx.marker.triangle", "ctx.marker.moon", "ctx.marker.square",
                                        "ctx.marker.cross",  "ctx.marker.skull"};
const char* const kShapeNameKeys[4] = {"common.circle", "common.rectangle",
                                       "common.cone", "annotation.shape.line"};

// The game's markers in the order of the marker bar, as the notes store them
constexpr WorldMarkerType kMarkerTypes[8] = {WorldMarkerType::Star,     WorldMarkerType::Circle,
                                             WorldMarkerType::Diamond,  WorldMarkerType::Triangle,
                                             WorldMarkerType::Moon,     WorldMarkerType::Square,
                                             WorldMarkerType::Cross,    WorldMarkerType::Skull};
constexpr AnnotationShape kShapeTypes[4] = {AnnotationShape::Circle, AnnotationShape::Rectangle,
                                            AnnotationShape::Cone, AnnotationShape::Line};

int markerIndex(WorldMarkerType type) {
    for (int i = 0; i < 8; ++i) {
        if (kMarkerTypes[i] == type) return i;
    }
    return -1;
}

int shapeIndex(AnnotationShape shape) {
    for (int i = 0; i < 4; ++i) {
        if (kShapeTypes[i] == shape) return i;
    }
    return 0;
}

void markerNames(const char* names[8]) {
    for (int i = 0; i < 8; ++i) names[i] = L(kMarkerNameKeys[i]);
}

void shapeNames(const char* names[4]) {
    for (int i = 0; i < 4; ++i) names[i] = L(kShapeNameKeys[i]);
}

void drawUnitRows(const SubjectMenuOwners& owners) {
    if (!owners.describe) return;
    if (!gUnitDescribed) {
        gUnit = owners.describe(gSubject.guid);
        gUnitDescribed = true;
    }
    const ui::UnitAction picked = ui::drawUnitMenu(gUnit);
    if (picked != ui::UnitAction::None && owners.act) owners.act(picked, gSubject.guid);
}

void drawSpotRows(const SubjectMenuOwners& owners) {
    const std::string at = LF("ctx.at_time_fmt", ui::menuTime(gSubject.atMs - owners.pullStartMs).c_str());
    awlui::MenuSubjectSpec caption;
    caption.name = L("ctx.add_to_map");
    caption.figure = at.c_str();
    awlui::MenuSubject(caption);

    const char* markers[8];
    markerNames(markers);
    const char* shapes[4];
    shapeNames(shapes);
    AnnotationManager* notes = owners.notes;
    const int marker = awlui::MenuGlyphRow("##markers", awlui::MarkerGlyphFn, 8, markers);
    const int shape = awlui::MenuGlyphRow("##shapes", awlui::ShapeGlyphFn, 4, shapes);
    if (notes && marker >= 0) {
        notes->setSelectedAnnotation(
            notes->createWorldMarker(kMarkerTypes[marker], gSubject.worldX, gSubject.worldY, gSubject.atMs));
    }
    if (notes && shape >= 0) {
        notes->setSelectedAnnotation(
            notes->createAnnotation(kShapeTypes[shape], gSubject.worldX, gSubject.worldY, gSubject.atMs));
    }

    awlui::MenuSeparator();
    int count = 0;
    if (notes) {
        for (const Annotation& note : notes->getAnnotations()) count += note.deleted ? 0 : 1;
    }
    const std::string figure = count > 0 ? std::to_string(count) : std::string();
    awlui::MenuItemSpec item;
    item.label = L("ctx.map_notes");
    item.figure = count > 0 ? figure.c_str() : nullptr;
    if (awlui::MenuItem(item) && owners.openMapNotes) owners.openMapNotes();
    if (owners.resetCamera && awlui::MenuItem(L("ctx.reset_camera"))) owners.resetCamera();
}

void drawNoteRows(const SubjectMenuOwners& owners, bool onlyAsk) {
    AnnotationManager* notes = owners.notes;
    const Annotation* note = notes ? notes->getAnnotation(gSubject.noteId) : nullptr;
    if (!note || note->deleted) {
        awlui::CloseContextMenu(kSubjectMenuId);
        return;
    }
    const float s = awlui::Scale();
    // A fixed width, so the question fits in every language without the
    // menu changing size under the mouse
    awlui::Reserve(ImVec2(264.0f * s, 0.0f));

    const int marker = markerIndex(note->worldMarkerType);
    const char* name = marker >= 0 ? L(kMarkerNameKeys[marker]) : L(kShapeNameKeys[shapeIndex(note->shape)]);
    const int32_t from = note->creationTimestamp_ms - owners.pullStartMs;
    std::string figure;
    if (marker < 0 && note->durationType == AnnotationDuration::Timed) {
        figure = ui::menuTime(from) + "\xE2\x80\x93" + ui::menuTime(from + note->durationMs);
    } else {
        figure = LF("ctx.from_time_fmt", ui::menuTime(from).c_str());
    }
    awlui::MenuSubjectSpec caption;
    caption.name = name;
    caption.figure = figure.c_str();
    caption.figureMono = true;
    caption.glyph = marker >= 0 ? awlui::MarkerGlyphFn : awlui::ShapeGlyphFn;
    caption.glyphKind = marker >= 0 ? marker : shapeIndex(note->shape);
    awlui::MenuSubject(caption);

    if (!onlyAsk) {
        if (marker >= 0) {
            // One click swaps the marker in place
            const char* markers[8];
            markerNames(markers);
            const int picked = awlui::MenuGlyphRow("##swap", awlui::MarkerGlyphFn, 8, markers, marker);
            if (picked >= 0 && picked != marker) {
                Annotation changed = *note;
                changed.worldMarkerType = kMarkerTypes[picked];
                float r = 1.0f;
                float g = 1.0f;
                float b = 1.0f;
                getWorldMarkerColor(changed.worldMarkerType, r, g, b);
                changed.color = {r, g, b, changed.color[3]};
                notes->updateAnnotation(gSubject.noteId, changed);
            }
        }
        awlui::MenuItemSpec edit;
        edit.label = L("ctx.edit");
        edit.shortcut = "Enter";
        if (awlui::MenuItem(edit) && owners.editNote) owners.editNote(gSubject.noteId);
    }

    if (gAskingDelete || onlyAsk) {
        const awlui::ConfirmResult answer =
            awlui::MenuConfirm("##delete_note", L("ctx.delete_note_q"), L("common.delete"), L("btn.keep"));
        if (answer == awlui::ConfirmResult::Confirmed) {
            notes->deleteAnnotation(gSubject.noteId);
            gAskingDelete = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            gAskingDelete = false;
            if (onlyAsk) awlui::CloseContextMenu(kSubjectMenuId);
        }
        return;
    }
    awlui::MenuSeparator();
    awlui::MenuItemSpec remove;
    remove.label = L("common.delete");
    remove.shortcut = "Del";
    remove.style = awlui::MenuItemStyle::Danger;
    // The question goes into this menu, so choosing the row keeps it open
    remove.keepOpen = true;
    if (awlui::MenuItem(remove)) gAskingDelete = true;
}

}  // namespace

void openSubjectMenu(const Subject& subject, ImVec2 at) {
    gSubject = subject;
    gAskingDelete = false;
    gUnitDescribed = false;
    awlui::OpenContextMenu(kSubjectMenuId, at);
}

void openUnitMenu(std::string_view guid, ImVec2 at) {
    Subject subject;
    subject.kind = Subject::Kind::Unit;
    subject.guid = std::string(guid);
    openSubjectMenu(subject, at);
}

void closeSubjectMenu() {
    awlui::CloseContextMenu(kSubjectMenuId);
    gAskingDelete = false;
}

const Subject* heldSubject() {
    return awlui::ContextMenuHeld(kSubjectMenuId) ? &gSubject : nullptr;
}

bool unitHeld(std::string_view guid) {
    const Subject* subject = heldSubject();
    return subject && subject->kind == Subject::Kind::Unit && subject->guid == guid;
}

void drawSubjectMenu(const SubjectMenuOwners& owners) {
    if (!awlui::BeginContextMenu(kSubjectMenuId)) {
        gAskingDelete = false;
        return;
    }
    if (!gSubject.hasTime) {
        gSubject.atMs = owners.nowMs;
        gSubject.hasTime = true;
    }
    // A unit opened from a panel learns where it stands when its menu
    // first draws, for markers dropped at its spot
    if (gSubject.kind == Subject::Kind::Unit && !gSubject.hasSpot && owners.spotOf) {
        if (const auto spot = owners.spotOf(gSubject.guid)) {
            gSubject.worldX = spot->x;
            gSubject.worldY = spot->y;
            gSubject.hasSpot = true;
        }
    }
    switch (gSubject.kind) {
        case Subject::Kind::Unit: drawUnitRows(owners); break;
        case Subject::Kind::MapSpot: drawSpotRows(owners); break;
        case Subject::Kind::Note: drawNoteRows(owners, false); break;
        case Subject::Kind::NoteDelete: drawNoteRows(owners, true); break;
        case Subject::Kind::None: break;
    }
    awlui::EndContextMenu();
}

void drawAddToMapRows(const SubjectMenuOwners& owners, std::string_view guid, std::string_view name) {
    AnnotationManager* notes = owners.notes;
    const std::string follows = LF("ctx.follows_fmt", std::string(name).c_str());
    awlui::MenuCaption(follows.c_str());
    const char* shapes[4];
    shapeNames(shapes);
    const int shape = awlui::MenuGlyphRow("##follow_shapes", awlui::ShapeGlyphFn, 4, shapes);
    awlui::MenuCaption(L("ctx.at_their_spot"));
    const char* markers[8];
    markerNames(markers);
    const int marker = awlui::MenuGlyphRow("##spot_markers", awlui::MarkerGlyphFn, 8, markers);
    if (!notes) return;
    const int32_t at = gSubject.atMs;
    if (shape >= 0) {
        notes->setSelectedAnnotation(notes->createActorAnchoredAnnotation(kShapeTypes[shape], std::string(guid), at));
    }
    if (marker >= 0 && gSubject.hasSpot) {
        notes->setSelectedAnnotation(notes->createWorldMarker(kMarkerTypes[marker], gSubject.worldX, gSubject.worldY, at));
    }
}

}  // namespace replay
