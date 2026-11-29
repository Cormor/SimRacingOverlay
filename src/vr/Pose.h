#pragma once

#include <cmath>
#include <limits>

namespace sro {
struct Vector3 {
    float x{}, y{}, z{};
};

struct Rotation {
    float x{}, y{}, z{}, w{1};
};

struct Pose {
    Rotation rotation;
    Vector3 position;
};

inline bool Finite(Vector3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool UnitRotation(Rotation q) {
    const double n = double(q.x) * q.x + double(q.y) * q.y + double(q.z) * q.z + double(q.w) * q.w;
    return std::abs(n - 1) < .0001;
}

inline Rotation Multiply(Rotation a, Rotation b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

inline Rotation Conjugate(Rotation q) { return {-q.x, -q.y, -q.z, q.w}; }

inline Rotation Normalize(Rotation q) {
    const float length = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    return {q.x/length, q.y/length, q.z/length, q.w/length};
}

inline float ToPosition(double value) {
    constexpr double max = (std::numeric_limits<float>::max)();
    return std::abs(value) <= max ? static_cast<float>(value) : std::numeric_limits<float>::quiet_NaN();
}

inline Vector3 RotateAndTranslate(Rotation q, Vector3 v, Vector3 translation) {
    const double x = q.x, y = q.y, z = q.z, w = q.w;
    const double tx = 2 * (y * v.z - z * v.y);
    const double ty = 2 * (z * v.x - x * v.z);
    const double tz = 2 * (x * v.y - y * v.x);
    return {
        ToPosition(v.x + w * tx + y * tz - z * ty + translation.x),
        ToPosition(v.y + w * ty + z * tx - x * tz + translation.y),
        ToPosition(v.z + w * tz + x * ty - y * tx + translation.z)
    };
}

inline Pose Compose(Pose base, Pose offset) {
    return {
        Normalize(Multiply(base.rotation, offset.rotation)),
        RotateAndTranslate(base.rotation, offset.position, base.position)
    };
}

inline Pose Inverse(Pose pose) {
    const auto rotation = Conjugate(pose.rotation);
    return {rotation, RotateAndTranslate(rotation, {-pose.position.x, -pose.position.y, -pose.position.z}, {})};
}
}
