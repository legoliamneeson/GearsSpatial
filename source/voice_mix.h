#pragma once
#include "mix_controls.h"
#include <atomic>
#include <array>

constexpr unsigned LaneCount=32;
constexpr unsigned CaptureWidth=Channels+LaneCount;

struct Direction {
    float x=0,y=0,z=1;
    bool Update(float right,float up,float front,float milliseconds,float smoothing) noexcept {
        float length=std::hypot(right,up,front);
        if(!std::isfinite(length)||length<.0001f)return false;
        right/=length;up/=length;front/=length;
        if(smoothing>0&&milliseconds<100){
            float a=1-std::exp(-std::max(milliseconds,1.f)/smoothing);
            // The short arc handles the rear seam. A true reversal has no
            // unique arc, so don't interpolate through a zero vector.
            if(x*right+y*up+z*front>-.98f){
                right=x+a*(right-x);up=y+a*(up-y);front=z+a*(front-z);
                float norm=std::hypot(right,up,front);
                right/=norm;up/=norm;front/=norm;
            }
        }
        x=right;y=up;z=front;return true;
    }
};

inline void AnchorFront(std::array<float,Channels>& m) noexcept {
    float power=0;
    for(unsigned c=0;c<Channels;c++)if(c!=3){power+=m[c]*m[c];m[c]=0;}
    m[0]=m[1]=std::sqrt(.5f*power);
}

// One writer under the voice-state lock. Render never waits for game code.
struct LaneState {
    Direction position;
    std::array<float,Channels> bed{};
    float priority=0;
};
struct Lane {
    std::atomic<unsigned> serial{0};
    std::atomic<float> values[Channels+4]{};
    void Publish(const LaneState& s) noexcept {
        serial.fetch_add(1);
        values[0]=s.position.x;values[1]=s.position.y;values[2]=s.position.z;values[3]=s.priority;
        for(unsigned c=0;c<Channels;c++)values[4+c]=s.bed[c];
        serial.fetch_add(1);
    }
    void Read(LaneState& previous) const noexcept {
        unsigned begin=serial.load();
        if(!begin||(begin&1))return;
        LaneState s;
        s.position={values[0],values[1],values[2]};s.priority=values[3];
        for(unsigned c=0;c<Channels;c++)s.bed[c]=values[4+c];
        if(serial.load()==begin)previous=s;
    }
};

struct ObjectBus {
    std::array<Lane,LaneCount> state;
    std::array<float,16384*LaneCount> pcm{};
    std::atomic<unsigned> capacity{0},active{0},peakActive{0};
    std::atomic<uint64_t> fallbackFrames{0};
};
