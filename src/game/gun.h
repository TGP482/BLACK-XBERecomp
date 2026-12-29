#pragma once
// The first person gun and view, as sprint.cpp, sights.cpp and lean.cpp move them
#include <cmath>

// turns from a towards b
inline void Turn(float& a, float& b, float degrees) {
    float angle = degrees * 3.14159265f / 180.0f;
    float s = std::sin(angle);
    float c = std::cos(angle);
    float old = a;
    a = old * c - b * s;
    b = old * s + b * c;
}

namespace sights {
float Raised();                  // 0 the gun is at the hip, 1 at the eye
void RaisePoint(float* point);   // a point in the world goes along with the gun
void RaiseMatrix(float* m);      // so does a matrix in the view
void SwapGun();                  // the player's gun matrix and the one it has at the hip trade places
}

namespace sprint {
bool Carrying();             // the gun is held low
bool Held(uint32_t inputs);  // its button, in the pad's inputs
}

namespace lean {
bool Leaning();
float Speed();  // times walking and running
}
