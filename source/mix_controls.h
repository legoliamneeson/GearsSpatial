#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <string>

extern "C" IMAGE_DOS_HEADER __ImageBase;
struct MixSettings {
    float front=1, rear=1, ambience=0, center=0, smoothingMs=25, playerRadius=0, ceiling=.98f;
    unsigned objectLimit=0;
    bool limiter=true;
    void Load(bool positioned) {
        wchar_t file[32768]{};
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&__ImageBase),&module))return;
        DWORD count=GetModuleFileNameW(module,file,32768);
        if(!count||count>=32768)return;
        std::wstring path(file,count);
        path.resize(path.find_last_of(L"\\/")+1);
        path+=L"SpatialAudio.ini";
        auto read=[&](const wchar_t* key,float fallback,float high){
            wchar_t raw[64]{};
            auto n=GetPrivateProfileStringW(L"SpatialAudio",key,L"",raw,64,path.c_str());
            if(!n||n>=63)return fallback;
            char buf[64]{};
            for(unsigned i=0;i<n;i++)buf[i]=static_cast<char>(raw[i]);
            float value=0;
            auto result=std::from_chars(buf,buf+n,value);
            return result.ec==std::errc{}&&result.ptr==buf+n&&std::isfinite(value)?std::clamp(value,0.f,high):fallback;
        };
        float height=read(L"HeightGain",1,2);
        front=height*read(L"FrontHeightGain",1,2);
        rear=height*read(L"RearHeightGain",1,2);
        ambience=read(L"HeightAmbience",0,1);
        center=read(L"CenterFill",0,.6f);
        smoothingMs=read(L"PositionSmoothingMs",25,150);
        playerRadius=read(L"PlayerRadius",0,100);
        limiter=read(L"PeakLimiter",1,1)!=0;
        ceiling=std::max(.25f,read(L"LimiterCeiling",.98f,1));
        objectLimit=positioned&&read(L"DynamicObjects",0,1)?static_cast<unsigned>(read(L"MaxDynamicObjects",32,32)):0;
    }
};

// Envelope followers run at 48 kHz. Fast ducking and slow recovery keep
// native center/height events in front of synthesized ambience.
struct BedProcessor {
    float bass[4]{}, heightEnvelope=0, centerEnvelope=0;
    void Process(float* block,unsigned frames,const MixSettings& mix) noexcept {
        for(unsigned i=0;i<frames;i++){
            auto p=block+i*12;
            for(int c=0;c<12;c++)if(!std::isfinite(p[c]))p[c]=0;
            if(mix.center>0){
                centerEnvelope=std::max(std::abs(p[2]),centerEnvelope*.9999f);
                if(p[0]*p[1]>0){
                    float common=std::copysign(std::min(std::abs(p[0]),std::abs(p[1])),p[0]);
                    float fill=mix.center*std::max(0.f,1-centerEnvelope*1000);
                    p[2]+=common*fill;
                    float reduction=common*(1-std::sqrt(1-.5f*fill*fill));
                    p[0]-=reduction;p[1]-=reduction;
                }
            }
            if(mix.ambience>0){
                heightEnvelope*=.99985f;
                for(int c=8;c<12;c++)heightEnvelope=std::max(heightEnvelope,std::abs(p[c]));
                float send=mix.ambience*std::max(0.f,1-heightEnvelope*100);
                for(int c=0;c<4;c++){
                    float sample=p[c<2?6+c:2+c];
                    bass[c]+=.02329f*(sample-bass[c]); // 180 Hz high pass
                    p[8+c]+=(sample-bass[c])*send;
                }
            }
            p[8]*=mix.front;p[9]*=mix.front;p[10]*=mix.rear;p[11]*=mix.rear;
        }
    }
};
