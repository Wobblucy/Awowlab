#pragma once

struct CameraSettings {
    bool enableFollow = true;
    float panSensitivity = 0.2f;
    float followSpeed = 3.0f;  // How fast camera follows (1=slow, 10=snappy)
    bool resetRequested = false;  // Flag to request camera reset to centroid
    bool orthographicMode = false;  // Toggle orthographic projection (top-down view)
};

// The rows Settings shows that differ from a fresh install: pan and follow
// speed (Follow and Top-down belong to the band)
inline int cameraDifferences(const CameraSettings& c) {
    const CameraSettings fresh;
    const auto differs = [](float a, float b) { return a < b - 0.001f || a > b + 0.001f; };
    return (differs(c.panSensitivity, fresh.panSensitivity) ? 1 : 0) +
           (differs(c.followSpeed, fresh.followSpeed) ? 1 : 0);
}
