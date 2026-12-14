#pragma once
#include <windows.h>
#include <array>
#include <atomic>
#include <thread>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include "mix_controls.h"

constexpr unsigned Channels = 12;
// PCM order: FL FR FC LFE BL BR SL SR TFL TFR TBL TBR.
#include "voice_mix.h"
struct AudioRing {
    ObjectBus bus;
    unsigned width=Channels;
    static constexpr uint64_t Capacity = 16384;
    alignas(64) std::atomic<uint64_t> written{0};
    alignas(64) std::atomic<uint64_t> read{0};
    std::array<float, Capacity * Channels> data{};
    std::atomic<uint64_t> overflows{0},peakQueued{0};
    uint64_t Queued() const noexcept {auto r=read.load(std::memory_order_acquire);return written.load(std::memory_order_acquire)-r;}
    void Push(const float* p, unsigned frames, bool silent) noexcept;
    unsigned Pop(float* p, unsigned frames, bool defer=false) noexcept;
    void Discard() noexcept;
};
struct SpatialOutput {
    MixSettings mix;
    AudioRing ring;
    std::atomic<bool> running{false}, active{false};
    std::atomic<DWORD> heartbeat{0};
    std::atomic<HRESULT> status{E_PENDING};
    std::atomic<uint64_t> frames{0}, inputFrames{0}, underruns{0}, clipped{0}, limitedFrames{0};
    std::array<std::atomic<float>, Channels> peak{};
    std::thread worker;
    bool Start();
    void Stop();
    bool Healthy() const noexcept { return active && DWORD(GetTickCount()-heartbeat.load())<250; }
    ~SpatialOutput(){Stop();}
private:
    void Run();
};

// Preserve the existing horizontal mix, transferring energy into four top
// channels according to the measured emitter elevation and azimuth.
inline std::array<float,Channels> LegacyHeightMatrix(const float* original, float x, float y, float z) {
    std::array<float,Channels> m{};
    std::copy_n(original,8,m.begin());
    float length=std::sqrt(x*x+y*y+z*z);
    if(!std::isfinite(length)||length<0.0001f)return m;
    x/=length;y/=length;z/=length;
    float elevation=std::asin(std::clamp(y,-1.f,1.f));
    constexpr float pi=3.14159265358979323846f;
    float lift=std::clamp((elevation-10.f*pi/180.f)/(50.f*pi/180.f),0.f,1.f);
    float energy=0;
    for(unsigned i=0;i<8;i++)if(i!=3)energy+=m[i]*m[i];
    float horizontal=std::sqrt(x*x+z*z);
    float lr=horizontal>0.0001f?x/horizontal:0;
    float fb=horizontal>0.0001f?z/horizontal:0;
    // X3DAudio uses positive Z forward; these coefficients map explicitly
    // to front/rear static objects and do not pass Z to Windows as a position.
    float w[4]={(1-lr)*(1+fb),(1+lr)*(1+fb),(1-lr)*(1-fb),(1+lr)*(1-fb)};
    float sum=w[0]+w[1]+w[2]+w[3];
    for(unsigned i=0;i<8;i++)if(i!=3)m[i]*=std::sqrt(1-lift);
    for(unsigned i=0;i<4;i++)m[8+i]=std::sqrt(std::max(0.f,energy*lift*w[i]/sum));
    return m;
}

// Focus the ceiling image between the nearest two top speakers. At the
// zenith, azimuth has no meaning: smoothly converge to a centered ceiling
// image instead of letting tiny X/Z changes flip it from front to back.
// Coordinates here are X3DAudio listener coordinates: +X right, +Z front.
inline std::array<float,Channels> HeightMatrix(const float* original,float x,float y,float z) {
    constexpr float pi=3.14159265358979323846f;
    std::array<float,Channels> m{};
    std::copy_n(original,8,m.begin());
    const float length=std::sqrt(x*x+y*y+z*z);
    if(!std::isfinite(length)||length<.0001f)return m;
    const float elevation=std::asin(std::clamp(y/length,-1.f,1.f));
    if(elevation<=10.f*pi/180.f)return m;
    // The same 10-60 degree range as the original test, with continuous
    // slopes at both ends. No extra gain is added to make height louder.
    const float t=std::clamp((elevation-10.f*pi/180.f)/(50.f*pi/180.f),0.f,1.f);
    const float topGain=std::sin(t*pi/2.f);
    const float floorGain=std::cos(t*pi/2.f);
    float energy=0;
    for(unsigned i=0;i<8;i++)if(i!=3)energy+=original[i]*original[i];
    // Clockwise speaker centers: TFR +45, TBR +135, TBL +225, TFL +315.
    float azimuth=std::atan2(x,z)-pi/4.f;
    if(azimuth<0)azimuth+=2.f*pi;
    const float sector=azimuth/(pi/2.f);
    const unsigned first=static_cast<unsigned>(sector)%4;
    const float fraction=sector-std::floor(sector);
    constexpr unsigned order[4]={1,3,2,0};
    float top[4]{};
    top[order[first]]=std::cos(fraction*pi/2.f);
    top[order[(first+1)%4]]=std::sin(fraction*pi/2.f);
    // Above 60 degrees, gradually center the image. Smoothstep ensures a
    // continuous approach from every azimuth, including through +/-180.
    float center=std::clamp((elevation-60.f*pi/180.f)/(30.f*pi/180.f),0.f,1.f);
    center=center*center*(3.f-2.f*center);
    float norm=0;
    for(auto& value:top){value=(1.f-center)*value+center*.5f;norm+=value*value;}
    const float scale=std::sqrt(energy/norm)*topGain;
    for(unsigned i=0;i<8;i++)if(i!=3)m[i]*=floorGain;
    for(unsigned i=0;i<4;i++)m[8+i]=top[i]*scale;
    return m;
}

// A bed-based, source-width-aware alternative to the tight directional mix.
// The inspected game already authors its azimuth, center weighting, spread,
// attenuation and occlusion into the native matrix. Project that distribution
// into the ceiling in POWER, rather than replacing every source with a point.
// This is custom tuning, not a reproduction of another game's panner.
inline std::array<float,Channels> ImmersiveMatrix(const float* original,float x,float y,float z) {
    constexpr float pi=3.14159265358979323846f;
    std::array<float,Channels> m{};
    std::copy_n(original,8,m.begin());
    const float length=std::hypot(x,y,z);
    if(!std::isfinite(length)||length<.0001f)return m;
    const float elevation=std::asin(std::clamp(y/length,-1.f,1.f));
    if(elevation<=5.f*pi/180.f)return m;
    float energy=0;
    for(unsigned c=0;c<8;c++){
        if(!std::isfinite(original[c]))return m;
        if(c!=3)energy+=original[c]*original[c];
    }
    if(!std::isfinite(energy)||energy<=0)return m;
    // Custom 5-55 degree transition. Smoothstep makes both endpoint slopes
    // zero; equal-power gains move energy instead of duplicating the bed.
    float t=std::clamp((elevation-5.f*pi/180.f)/(50.f*pi/180.f),0.f,1.f);
    t=t*t*(3.f-2.f*t);
    const float floorGain=std::cos(t*pi/2.f),topGain=std::sin(t*pi/2.f);
    auto power=[&](unsigned c){return original[c]*original[c];};
    // Matching corners stay at those corners. Center and side energy sits
    // halfway between the corresponding ceiling pair. Each column sums to 1.
    float top[4]={power(0)+.5f*(power(2)+power(6)),
                  power(1)+.5f*(power(2)+power(7)),
                  power(4)+.5f*power(6),
                  power(5)+.5f*power(7)};
    // A source directly overhead has no front/back azimuth. Converge in
    // power to a centered ceiling image, without a singularity at the pole.
    float center=std::clamp((elevation-55.f*pi/180.f)/(35.f*pi/180.f),0.f,1.f);
    center=center*center*(3.f-2.f*center);
    for(unsigned c=0;c<8;c++)if(c!=3)m[c]*=floorGain;
    for(unsigned c=0;c<4;c++)m[8+c]=std::sqrt(std::max(0.f,(1.f-center)*top[c]+center*energy*.25f))*topGain;
    return m;
}

// A single gain for all channels preserves their instantaneous balance.
// Fast attack / 100 ms release, without adding a lookahead buffer.
struct LinkedLimiter {
    double gain=1.;
    uint64_t Process(float* block,unsigned frames,float ceiling=.98f,float* const* extra=nullptr,unsigned count=0) noexcept {
        uint64_t limited=0;
        constexpr double release=.00020831163; // 1-exp(-1/(48000*.1))
        for(unsigned f=0;f<frames;f++){
            float largest=0;
            for(unsigned c=0;c<Channels;c++){
                auto& v=block[f*Channels+c];if(!std::isfinite(v))v=0;
                largest=std::max(largest,std::abs(v));
            }
            for(unsigned i=0;i<count;i++)if(extra[i])largest=std::max(largest,std::abs(extra[i][f]));
            const float target=largest>ceiling?ceiling/largest:1.f;
            gain=target<gain?target:gain+(target-gain)*release;
            if(target==1.f&&gain>.999999)gain=1.;
            if(gain<.99999f)limited++;
            for(unsigned i=0;i<count;i++)if(extra[i])extra[i][f]*=static_cast<float>(gain);
            for(unsigned c=0;c<Channels;c++)block[f*Channels+c]*=static_cast<float>(gain);
        }
        return limited;
    }
};
