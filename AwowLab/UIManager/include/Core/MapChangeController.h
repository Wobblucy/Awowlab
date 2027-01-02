#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include "OutputWriter.h"  // For MapChangeEvent (needed for unordered_map)
class RenderingCoordinator;
class FrameDataProvider;
class PlaybackController;
class EncounterTextureManager;

// Handles map switching logic with anti-flicker protection
class MapChangeController {
public:
    MapChangeController();

    // Set dependencies
    void setRenderingCoordinator(RenderingCoordinator* coordinator) { renderingCoordinator_ = coordinator; }
    void setFrameDataProvider(FrameDataProvider* provider) { frameDataProvider_ = provider; }
    void setPlaybackController(PlaybackController* controller) { playbackController_ = controller; }
    void setEncounterTextureManager(EncounterTextureManager* manager) { encounterTextureManager_ = manager; }

    // Set current encounter ID for encounter-specific texture loading
    void setCurrentEncounterId(uint32_t encounterId) { currentEncounterId_ = encounterId; }

    // Load map change events from parsed log
    void loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges);
    // The same fight with its rooms changed; what is up stays up until it is wrong
    void replaceMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges);

    // Set initial map from first event (called when EventDatabase is loaded)
    // fallbackX/fallbackY: center for fallback grid when no map bounds available
    void setInitialMap(uint16_t mapId, float fallbackX = 0.0f, float fallbackY = 0.0f);

    // Update map based on actor positions (called every 0.5s)
    void updateMapFromActorPositions();

    // Preload upcoming map textures (10s lookahead, switch 3s ahead)
    void preloadUpcomingMapTextures();

    // Clear all map data (called when switching encounters)
    void clear();

    // Whether an actor on this map still stands on the encounter's own floor
    // picture: the map the picture was put up for, or the first one known when
    // the pull's first event had none
    static bool isEncounterFloor(bool hasPicture, uint16_t pictureMapId, uint16_t mapId) {
        return hasPicture && (pictureMapId == 0 || pictureMapId == mapId);
    }

    // Get current map ID
    uint16_t getCurrentMapId() const { return currentMapId_; }

    // Access map data by ID
    const MapChangeEvent* getMapData(uint16_t mapId) const;

private:
    // A change to another map in the next 3 s of the replay, or null
    const MapChangeEvent* nextRoomChange() const;

    // Puts up the encounter's own floor picture. False if it has none.
    bool showEncounterFloor(uint16_t room = 1);
    // Whoever says which room it is knows it for every moment, so the floor
    // goes by the clock alone, forwards and backwards
    void followRooms();
    // Follows the raid to another map: the encounter's picture if this is its
    // map, the world map otherwise
    void switchMap(uint16_t mapId, const std::string& name, float x1, float y1, float x2, float y2);

    // Anti-flicker: duration to ignore map changes after a switch
    static constexpr double MAP_STICKY_DURATION_S = 3.0;

    RenderingCoordinator* renderingCoordinator_ = nullptr;
    FrameDataProvider* frameDataProvider_ = nullptr;
    PlaybackController* playbackController_ = nullptr;
    EncounterTextureManager* encounterTextureManager_ = nullptr;

    std::vector<MapChangeEvent> mapChangeEvents_;
    std::unordered_map<uint16_t, MapChangeEvent> mapIdToData_;
    uint16_t currentMapId_ = 0;
    uint16_t currentRoom_ = 0;
    bool roomsKnown_ = false;
    uint32_t currentEncounterId_ = 0;
    bool hasEncounterFloor_ = false;
    uint16_t encounterFloorMapId_ = 0;  // 0 until an event names the map
    double lastMapChangeTime_ = 0.0;
    double lastCheckTime_ = 0.0;
};
