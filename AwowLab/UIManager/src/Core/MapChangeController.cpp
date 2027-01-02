#include "Core/MapChangeController.h"
#include "Core/RenderingCoordinator.h"
#include "Core/FrameDataProvider.h"
#include "Playback/PlaybackController.h"
#include "UI/EncounterTextureManager.h"
#include "../../Database/OutputWriter.h"  // For MapChangeEvent
#include "Core/CurrentEncounter.h"
#include "AwlUI/Layout.h"
#include <imgui.h>

#include <algorithm>

MapChangeController::MapChangeController() = default;

void MapChangeController::loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges) {
    currentMapId_ = 0;
    currentRoom_ = 0;
    roomsKnown_ = false;
    hasEncounterFloor_ = false;
    encounterFloorMapId_ = 0;
    replaceMapChangeEvents(mapChanges);
}

void MapChangeController::replaceMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges) {
    // Once there were rooms, it stays with the clock: the last one may be gone
    roomsKnown_ = roomsKnown_ || std::ranges::any_of(mapChanges, [](const MapChangeEvent& e) { return e.room != 0; });
    mapChangeEvents_ = mapChanges;
    mapIdToData_.clear();

    // Build mapId -> full event data lookup (includes bounds for floor positioning)
    for (const auto& mapEvent : mapChanges) {
        if (mapIdToData_.find(static_cast<uint16_t>(mapEvent.map_id)) == mapIdToData_.end()) {
            mapIdToData_[static_cast<uint16_t>(mapEvent.map_id)] = mapEvent;
        }
    }
}

bool MapChangeController::showEncounterFloor(uint16_t room) {
    if (currentEncounterId_ == 0 || !encounterTextureManager_ || !renderingCoordinator_) {
        return false;
    }
    const MapWorldBounds bounds = encounterTextureManager_->setCurrentEncounter(currentEncounterId_, room);
    if (!bounds.valid) {
        return false;
    }
    auto [texWidth, texHeight] = encounterTextureManager_->getCurrentTextureDimensions();
    renderingCoordinator_->setMapBoundsWithTexture(
        bounds.minX, bounds.minY, bounds.maxX, bounds.maxY,
        encounterTextureManager_->getCurrentImageView(),
        encounterTextureManager_->getCurrentSampler(),
        texWidth, texHeight);
    // Pass encounter texture directly to minimap (syncMinimapWorldMap only checks WorldMapTextureManager)
    renderingCoordinator_->setMinimapWorldMap(
        bounds.minX, bounds.maxX, bounds.minY, bounds.maxY,
        encounterTextureManager_->getCurrentImGuiTextureID());
    return true;
}

void MapChangeController::followRooms() {
    const MapChangeEvent* now = &mapChangeEvents_.front();
    for (const MapChangeEvent& e : mapChangeEvents_) {
        if (e.timestamp_ms <= playbackController_->getCurrentTime()) now = &e;
    }
    const auto mapId = static_cast<uint16_t>(now->map_id);
    const uint16_t room = (std::max)(now->room, uint16_t{1});
    if (mapId == currentMapId_ && room == currentRoom_) return;
    // The first map is the one the first picture is of
    const bool ours = room > 1 || mapId == static_cast<uint16_t>(mapChangeEvents_.front().map_id);
    currentMapId_ = mapId;
    currentRoom_ = room;
    CurrentEncounter::instance().setMapId(mapId);
    if (ours && (showEncounterFloor(room) || room > 1)) return;      // without a picture the one before stays
    renderingCoordinator_->setMapBounds(mapId, now->map_name, now->x1, now->y1, now->x2, now->y2);
    renderingCoordinator_->syncMinimapWorldMap();
}

void MapChangeController::switchMap(uint16_t mapId, const std::string& name,
                                    float x1, float y1, float x2, float y2) {
    const bool pictureIsUp = currentMapId_ == encounterFloorMapId_;
    currentMapId_ = mapId;

    // Snapshot export reads the resolved map ID from CurrentEncounter
    CurrentEncounter::instance().setMapId(mapId);

    if (isEncounterFloor(hasEncounterFloor_, encounterFloorMapId_, mapId)) {
        encounterFloorMapId_ = mapId;
        if (!pictureIsUp) {
            showEncounterFloor();
        }
        return;
    }
    if (renderingCoordinator_) {
        renderingCoordinator_->setMapBounds(mapId, name, x1, y1, x2, y2);
        renderingCoordinator_->syncMinimapWorldMap();
    }
}

void MapChangeController::setInitialMap(uint16_t mapId, float fallbackX, float fallbackY) {
    if (mapId != 0 && mapId == currentMapId_) {
        return;
    }

    // An encounter-specific texture overrides mapId-based loading. It is keyed
    // by encounter id, so it works even when mapId == 0.
    // The later rooms' pictures are read now, not in the middle of the fight.
    for (const MapChangeEvent& e : mapChangeEvents_) {
        if (e.room > 1 && encounterTextureManager_) encounterTextureManager_->setCurrentEncounter(currentEncounterId_, e.room);
    }
    if (showEncounterFloor()) {
        currentRoom_ = 1;
        hasEncounterFloor_ = true;
        encounterFloorMapId_ = mapId;
        if (mapId != 0) {
            currentMapId_ = mapId;
            CurrentEncounter::instance().setMapId(mapId);
        }
        return;
    }

    if (mapId == 0) {
        return;
    }

    currentMapId_ = mapId;

    // Snapshot export reads the resolved map ID from CurrentEncounter
    CurrentEncounter::instance().setMapId(mapId);

    auto it = mapIdToData_.find(mapId);
    if (it != mapIdToData_.end() && renderingCoordinator_) {
        const MapChangeEvent& mapData = it->second;
        bool hasValidBounds = (mapData.x1 != 0.0f || mapData.y1 != 0.0f ||
                               mapData.x2 != 0.0f || mapData.y2 != 0.0f);
        if (hasValidBounds) {
            renderingCoordinator_->setMapBounds(mapId, mapData.map_name,
                                                 mapData.x1, mapData.y1,
                                                 mapData.x2, mapData.y2);
        } else {
            // MAP_CHANGE bounds are zero - use first actor position as fallback
            float minX = fallbackX - 150.0f;
            float minY = fallbackY - 150.0f;
            float maxX = fallbackX + 150.0f;
            float maxY = fallbackY + 150.0f;
            renderingCoordinator_->setMapBounds(mapId, mapData.map_name, minX, minY, maxX, maxY);
        }
        renderingCoordinator_->syncMinimapWorldMap();
    } else if (renderingCoordinator_) {
        // No MAP_CHANGE data for this map - use actor position bounds if available
        float minX = 0, minY = 0, maxX = 0, maxY = 0;
        if (frameDataProvider_ && frameDataProvider_->hasBounds()) {
            minX = frameDataProvider_->getMinX();
            minY = frameDataProvider_->getMinY();
            maxX = frameDataProvider_->getMaxX();
            maxY = frameDataProvider_->getMaxY();
        } else if (fallbackX != 0.0f || fallbackY != 0.0f) {
            // Use first actor position as fallback center (300x300 grid)
            minX = fallbackX - 150.0f;
            minY = fallbackY - 150.0f;
            maxX = fallbackX + 150.0f;
            maxY = fallbackY + 150.0f;
        }
        // Called even with zero bounds; setMapBounds then builds a fallback grid floor
        renderingCoordinator_->setMapBounds(mapId, "", minX, minY, maxX, maxY);
        renderingCoordinator_->syncMinimapWorldMap();
    }
}

void MapChangeController::updateMapFromActorPositions() {
    if (roomsKnown_) return;
    double currentTime = awlui::Now();

    if (currentTime - lastCheckTime_ < 0.5) {
        return;
    }
    lastCheckTime_ = currentTime;

    if (!frameDataProvider_) {
        return;
    }

    uint16_t actorMapId = frameDataProvider_->getCurrentMapId();
    if (actorMapId == 0 || actorMapId == currentMapId_) {
        return;
    }

    // The floor went ahead to the next room; nobody is there yet
    if (const MapChangeEvent* next = nextRoomChange(); next && next->map_id == currentMapId_) return;

    // Anti-flicker: don't switch if we just changed maps
    if (currentTime - lastMapChangeTime_ < MAP_STICKY_DURATION_S) {
        return;
    }

    lastMapChangeTime_ = currentTime;

    // Actor position bounds, used for the fallback grid floor
    float minX = 0, minY = 0, maxX = 0, maxY = 0;
    if (frameDataProvider_->hasBounds()) {
        minX = frameDataProvider_->getMinX();
        minY = frameDataProvider_->getMinY();
        maxX = frameDataProvider_->getMaxX();
        maxY = frameDataProvider_->getMaxY();
    }
    switchMap(actorMapId, "", minX, minY, maxX, maxY);
}

void MapChangeController::preloadUpcomingMapTextures() {
    if (mapChangeEvents_.empty() || !playbackController_ || !renderingCoordinator_) {
        return;
    }

    if (roomsKnown_) {
        followRooms();
        return;
    }

    int32_t currentTime = playbackController_->getCurrentTime();
    constexpr int32_t PRELOAD_WINDOW_MS = 10000;

    for (const auto& mapEvent : mapChangeEvents_) {
        int32_t timeUntilEvent = mapEvent.timestamp_ms - currentTime;

        if (timeUntilEvent > 0 && timeUntilEvent <= PRELOAD_WINDOW_MS) {
            renderingCoordinator_->preloadMapTexture(mapEvent.map_id);
        }
    }

    // Switch a little before the event fires
    const MapChangeEvent* next = nextRoomChange();
    if (!next || next->map_id == currentMapId_) return;

    // Anti-flicker: don't switch if we just changed maps
    const double currentRealTime = awlui::Now();
    if (currentRealTime - lastMapChangeTime_ < MAP_STICKY_DURATION_S) return;

    lastMapChangeTime_ = currentRealTime;
    switchMap(static_cast<uint16_t>(next->map_id), next->map_name, next->x1, next->y1, next->x2, next->y2);
}

const MapChangeEvent* MapChangeController::nextRoomChange() const {
    constexpr int32_t kAheadMs = 3000;
    if (!playbackController_) return nullptr;
    const int32_t now = playbackController_->getCurrentTime();
    for (const auto& event : mapChangeEvents_) {
        if (event.timestamp_ms > now && event.timestamp_ms - now <= kAheadMs) return &event;
    }
    return nullptr;
}

void MapChangeController::clear() {
    mapChangeEvents_.clear();
    mapIdToData_.clear();
    currentMapId_ = 0;
    currentRoom_ = 0;
    roomsKnown_ = false;
    hasEncounterFloor_ = false;
    encounterFloorMapId_ = 0;
    lastMapChangeTime_ = 0.0;
    lastCheckTime_ = 0.0;

    if (renderingCoordinator_) {
        renderingCoordinator_->clearMapBounds();
    }
}

const MapChangeEvent* MapChangeController::getMapData(uint16_t mapId) const {
    auto it = mapIdToData_.find(mapId);
    if (it != mapIdToData_.end()) {
        return &it->second;
    }
    return nullptr;
}
