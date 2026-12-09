#pragma once
#include "json.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace sro {

// Exact port of layout.js + layout-preset.js stage computation and layout cleaning,
// so desktopScene() and writeLayout() produce identical coordinates to Electron.
struct ControlDef {
    const char* id;
    double bx, by, bw, bh;
    double lx, ly, lw, lh;
    int z;
    double presetX, presetY, presetSx, presetSy;
    bool presetEnabled;
};

inline const std::array<ControlDef, 18>& LayoutControlDefs() {
    static const std::array<ControlDef, 18> kDefs = {{
        {"wheel",         180, 130, 640, 640, 125, 108, 750, 682,  0, 0.0, 0.0, 1.0, 1.0, true},
        {"brake",          27, 165,  86, 573,  27, 165,  86, 573,  1, 0.0, 0.0, 1.0, 1.0, true},
        {"throttle",      887, 165,  86, 573, 887, 165,  86, 573,  2, 0.0, 0.0, 1.0, 1.0, true},
        {"slip0",         120, 171, 185, 248, 120, 171, 185, 248,  3, 0.0, 0.0, 1.0, 1.0, true},
        {"slip1",         695, 171, 185, 248, 695, 171, 185, 248,  4, 0.0, 0.0, 1.0, 1.0, true},
        {"slip2",         120, 521, 185, 248, 120, 521, 185, 248,  5, 0.0, 0.0, 1.0, 1.0, true},
        {"slip3",         695, 521, 185, 248, 695, 521, 185, 248,  6, 0.0, 0.0, 1.0, 1.0, true},
        {"frontResponse", 148,  23, 194,  48, 135,  13, 220,  96,  7, 0.0, -14.0, 2.0, 2.0, true},
        {"rearResponse",  658,  23, 194,  48, 645,  13, 220,  96,  8, 0.0, -14.0, 2.0, 2.0, true},
        {"frontLateral",  234, 101, 552,  36, 245, 102, 510,  34,  9, 0.0, 0.0, 1.0, 1.0, true},
        {"rearLateral",   234, 769, 552,  36, 245, 770, 510,  34, 10, 0.0, 0.0, 1.0, 1.0, true},
        {"handling",      390,  30, 220,  80, 390,  30, 220,  80, 11, 0.0, 0.0, 1.0, 1.0, true},
        {"decel",         422, 642, 156,  70, 422, 642, 156,  70, 12, 0.0, 0.0, 1.0, 1.0, true},
        {"handbrake",     434, 499, 132, 107, 434, 499, 132, 107, 13, 0.0, 0.0, 1.0, 1.0, true},
        {"statuses",      265, 800, 470,  48, 265, 800, 470,  48, 14, 0.0, 0.0, 1.0, 1.0, true},
        {"gBall",         426, 343, 175, 160, 426, 343, 175, 160, 15, 8.128868311309134, 33.53194061810086, 1.3948303899441306, 1.3948303899441306, true},
        {"flags",         370, -89, 260,  64, 370, -89, 260,  64, 16, 0.0, 0.0, 1.0, 1.0, true},
        {"dashboard",     370, 210, 260,  83, 370, 210, 260,  83, 17, 0.0, 0.0, 1.0, 1.0, false},
    }};
    return kDefs;
}

inline double ClampVal(double v, double a, double b) {
    return std::max(a, std::min(b, v));
}

inline Json ComputeScreenStage(double width, double height, const Json& placement) {
    // Compute aggregate bounds of all 18 default controls (exact match to layout.js:screenStage)
    double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    for (const auto& d : LayoutControlDefs()) {
        double cx = d.bx + d.bw * 0.5 + d.presetX;
        double cy = d.by + d.bh * 0.5 + d.presetY;
        double hw = d.bw * 0.5 * d.presetSx;
        double hh = d.bh * 0.5 * d.presetSy;
        minX = std::min(minX, cx - hw);
        minY = std::min(minY, cy - hh);
        maxX = std::max(maxX, cx + hw);
        maxY = std::max(maxY, cy + hh);
    }
    double bw = maxX - minX;
    double bh = maxY - minY;
    double edge = ClampVal(placement.get("edgeRatio").isNumber() ? placement.get("edgeRatio").n : 0.02, 0.0, 0.2);
    double bottom = ClampVal(placement.get("bottomRatio").isNumber() ? placement.get("bottomRatio").n : 0.02, 0.0, 0.4);
    double anchor = ClampVal(placement.get("anchorX").isNumber() ? placement.get("anchorX").n : 0.5, 0.0, 1.0);
    double heightRatio = ClampVal(placement.get("heightRatio").isNumber() ? placement.get("heightRatio").n : 0.42662290502793293, 0.05, 0.95);
    double scale = std::min({height * heightRatio / bh, width * (1.0 - edge * 2.0) / bw, height * (1.0 - bottom - edge) / bh});
    double center = ClampVal(width * anchor, bw * scale * 0.5 + width * edge, width - bw * scale * 0.5 - width * edge);
    Json s = Json::object();
    s["width"] = width;
    s["height"] = height;
    s["originX"] = center - (minX + bw * 0.5) * scale;
    s["originY"] = height * (1.0 - bottom) - (minY + bh) * scale;
    s["scale"] = scale;
    return s;
}

inline Json ValidStage(const Json& s) {
    auto num = [&](const char* k, double a, double b, double def) {
        const auto& v = s.get(k);
        return v.isNumber() && std::isfinite(v.n) ? ClampVal(v.n, a, b) : def;
    };
    Json out = Json::object();
    out["width"] = num("width", 320.0, 16384.0, 1000.0);
    out["height"] = num("height", 200.0, 16384.0, 1000.0);
    out["originX"] = num("originX", -16000.0, 16000.0, 0.0);
    out["originY"] = num("originY", -16000.0, 16000.0, 110.0);
    out["scale"] = num("scale", 0.02, 8.0, 1.0);
    for (const char* k : {"pixelWidth", "pixelHeight", "monitorPixelWidth", "monitorPixelHeight"}) {
        const auto& v = s.get(k);
        if (v.isNumber() && std::isfinite(v.n) && v.n > 0.0) {
            out[k] = std::round(ClampVal(v.n, 1.0, 32768.0));
        }
    }
    return out;
}

inline bool IsValidFaceId(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    if (!(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

inline Json CleanWheelSettings(const Json& w) {
    Json out = Json::object();
    std::string faceId = w.get("faceId").asStr("default");
    if (!IsValidFaceId(faceId)) faceId = "default";
    out["faceId"] = faceId;
    // Exact whitelist from wheel-profile.js: ['auto', 'separate', 'hidden']
    std::string dm = w.get("dashboardMode").asStr("auto");
    if (dm != "auto" && dm != "separate" && dm != "hidden") dm = "auto";
    out["dashboardMode"] = dm;
    Json maps = Json::object();
    if (w.get("buttonMaps").isObject()) {
        int faceCount = 0;
        for (const auto& kv : w.get("buttonMaps").o) {
            if (faceCount >= 32) break;
            if (!IsValidFaceId(kv.first) || !kv.second.isObject()) continue;
            Json cleanFace = Json::object();
            int ctrlCount = 0;
            for (const auto& ck : kv.second.o) {
                if (ctrlCount >= 52) break;
                if (ck.first == "__proto__" || ck.first == "constructor" || ck.first == "prototype") continue;
                if (!ck.second.isArray()) continue;
                Json nums = Json::array();
                for (const auto& item : ck.second.a) {
                    if (!item.isNumber() || !std::isfinite(item.n) || std::floor(item.n) != item.n) continue;
                    int v = item.asInt(-1);
                    if (v < 1 || v > 512) continue;
                    bool dup = false;
                    for (const auto& ex : nums.a) if (ex.asInt(-1) == v) { dup = true; break; }
                    if (!dup) nums.a.push_back(v);
                }
                if (!nums.a.empty()) {
                    cleanFace[ck.first] = std::move(nums);
                    ++ctrlCount;
                }
            }
            if (!cleanFace.o.empty()) {
                maps[kv.first] = std::move(cleanFace);
                ++faceCount;
            }
        }
    }
    out["buttonMaps"] = std::move(maps);
    return out;
}

inline Json CleanLayout(const Json& input) {
    Json out = Json::object();
    out["version"] = 3;
    out["stage"] = input.get("stage").isObject()
        ? ValidStage(input.get("stage"))
        : ValidStage(ComputeScreenStage(1000.0, 1000.0, Json()));
    out["wheel"] = CleanWheelSettings(input.get("wheel"));

    Json controls = Json::object();
    int ver = input.get("version").isNumber() ? input.get("version").asInt(2) : 2;
    const auto& inControls = input.get("controls");
    for (const auto& d : LayoutControlDefs()) {
        double x = d.presetX, y = d.presetY, sx = d.presetSx, sy = d.presetSy;
        double rotation = 0.0, z = static_cast<double>(d.z);
        bool enabled = d.presetEnabled, locked = false;
        double opacity = 1.0, textOpacity = 1.0, imageOpacity = 1.0;

        if (inControls.isObject() && inControls.has(d.id) && inControls.get(d.id).isObject()) {
            const auto& c = inControls.get(d.id);
            auto readNum = [&](const char* k, double& dst) {
                const auto& v = c.get(k);
                if (v.isNumber() && std::isfinite(v.n)) dst = v.n;
            };
            readNum("x", x); readNum("y", y); readNum("sx", sx); readNum("sy", sy);
            readNum("rotation", rotation); readNum("z", z);
            readNum("opacity", opacity); readNum("textOpacity", textOpacity); readNum("imageOpacity", imageOpacity);
            if (c.has("enabled") && c.get("enabled").isBool()) enabled = c.get("enabled").b;
            else enabled = true;
            if (c.has("locked") && c.get("locked").isBool()) locked = c.get("locked").b;
            else locked = false;
            if (ver < 3) {
                double cxIn = c.get("x").isNumber() ? c.get("x").n : 0.0;
                double cyIn = c.get("y").isNumber() ? c.get("y").n : 0.0;
                x = cxIn + (d.lx + d.lw * 0.5 - d.bx - d.bw * 0.5) * (1.0 - sx);
                y = cyIn + (d.ly + d.lh * 0.5 - d.by - d.bh * 0.5) * (1.0 - sy);
            }
        }
        x = ClampVal(x, -160000.0, 160000.0);
        y = ClampVal(y, -160000.0, 160000.0);
        sx = ClampVal(sx, 0.2, 4.0);
        sy = ClampVal(sy, 0.2, 4.0);
        double wrapped = std::fmod(rotation, 360.0);
        rotation = std::fmod(wrapped + 540.0, 360.0) - 180.0;
        z = ClampVal(std::round(z), -1000.0, 1000.0);
        opacity = ClampVal(opacity, 0.0, 1.0);
        textOpacity = ClampVal(textOpacity, 0.0, 1.0);
        imageOpacity = ClampVal(imageOpacity, 0.0, 1.0);

        Json v = Json::object();
        v["x"] = x; v["y"] = y; v["sx"] = sx; v["sy"] = sy;
        v["rotation"] = rotation; v["z"] = z;
        v["enabled"] = enabled; v["locked"] = locked;
        v["opacity"] = opacity; v["textOpacity"] = textOpacity; v["imageOpacity"] = imageOpacity;
        controls[d.id] = std::move(v);
    }
    controls["dashboard"]["enabled"] = (out["wheel"]["dashboardMode"].asStr() == "separate");
    out["controls"] = std::move(controls);
    return out;
}

}  // namespace sro
