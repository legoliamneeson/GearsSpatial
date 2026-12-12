#include "spatial.h"
#include <mmdeviceapi.h>
#include <spatialaudioclient.h>
#include <wrl/client.h>
#include <avrt.h>
#include <vector>
#include <cstring>

using Microsoft::WRL::ComPtr;
void AudioRing::Push(const float* p,unsigned n,bool silent) noexcept {
    auto w=written.load(std::memory_order_relaxed),r=read.load(std::memory_order_acquire);
    if(n>Capacity-(w-r)){overflows.fetch_add(n,std::memory_order_relaxed);return;}
    for(unsigned f=0;f<n;f++){
        float* dst=&data[((w+f)%Capacity)*Channels];
        if(silent)std::fill_n(dst,Channels,0.f);else std::copy_n(p+f*Channels,Channels,dst);
    }
    written.store(w+n,std::memory_order_release);
    auto queued=w+n-r,previous=peakQueued.load(std::memory_order_relaxed);
    if(queued>previous)peakQueued.store(queued,std::memory_order_relaxed);
}
unsigned AudioRing::Pop(float* p,unsigned n) noexcept {
    auto r=read.load(std::memory_order_relaxed),w=written.load(std::memory_order_acquire);
    // Preserve queued audio. The old shortcut silently discarded part of
    // a line after a scheduling stall once the queue exceeded 4096 frames.
    unsigned available=static_cast<unsigned>(std::min<uint64_t>(n,w-r));
    for(unsigned f=0;f<available;f++)std::copy_n(&data[((r+f)%Capacity)*Channels],Channels,p+f*Channels);
    std::fill(p+available*Channels,p+n*Channels,0.f);
    read.store(r+available,std::memory_order_release);return available;
}
void AudioRing::Discard() noexcept {read.store(written.load(std::memory_order_acquire),std::memory_order_release);}
bool SpatialOutput::Start(){
    if(running)return active;
    if(worker.joinable())worker.join();
    ring.Discard();status=E_PENDING;running=true;
    worker=std::thread(&SpatialOutput::Run,this);
    for(int i=0;i<500&&status==E_PENDING;i++)Sleep(10);
    return status==S_OK;
}
void SpatialOutput::Stop(){running=false;if(worker.joinable())worker.join();active=false;}
void SpatialOutput::Run(){
    HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    DWORD task=0;HANDLE mmcss=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
    auto work=[&]()->HRESULT{
        if(FAILED(com))return com;
        if(!event)return HRESULT_FROM_WIN32(GetLastError());
        ComPtr<IMMDeviceEnumerator> en;ComPtr<IMMDevice> dev;ComPtr<ISpatialAudioClient> client;
        HRESULT hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&en));if(FAILED(hr))return hr;
        hr=en->GetDefaultAudioEndpoint(eRender,eMultimedia,&dev);if(FAILED(hr))return hr;
        hr=dev->Activate(__uuidof(ISpatialAudioClient),CLSCTX_INPROC_SERVER,nullptr,&client);if(FAILED(hr))return hr;
        WAVEFORMATEX fmt{};fmt.wFormatTag=WAVE_FORMAT_IEEE_FLOAT;fmt.nChannels=1;fmt.nSamplesPerSec=48000;fmt.nAvgBytesPerSec=192000;fmt.nBlockAlign=4;fmt.wBitsPerSample=32;
        hr=client->IsAudioObjectFormatSupported(&fmt);if(hr!=S_OK)return FAILED(hr)?hr:E_FAIL;
        AudioObjectType types[Channels]={AudioObjectType_FrontLeft,AudioObjectType_FrontRight,AudioObjectType_FrontCenter,AudioObjectType_LowFrequency,AudioObjectType_BackLeft,AudioObjectType_BackRight,AudioObjectType_SideLeft,AudioObjectType_SideRight,AudioObjectType_TopFrontLeft,AudioObjectType_TopFrontRight,AudioObjectType_TopBackLeft,AudioObjectType_TopBackRight};
        unsigned mask=0;for(auto t:types)mask|=t;
        SpatialAudioObjectRenderStreamActivationParams params{};
        params.ObjectFormat=&fmt;params.StaticObjectTypeMask=static_cast<AudioObjectType>(mask);params.Category=AudioCategory_GameEffects;params.EventHandle=event;
        PROPVARIANT pv{};pv.vt=VT_BLOB;pv.blob.cbSize=sizeof(params);pv.blob.pBlobData=reinterpret_cast<BYTE*>(&params);
        ComPtr<ISpatialAudioObjectRenderStream> stream;
        hr=client->ActivateSpatialAudioStream(&pv,__uuidof(ISpatialAudioObjectRenderStream),&stream);if(FAILED(hr))return hr;
        std::array<ComPtr<ISpatialAudioObject>,Channels> objects;
        for(unsigned c=0;c<Channels;c++){hr=stream->ActivateSpatialAudioObject(types[c],&objects[c]);if(FAILED(hr))return hr;}
        hr=stream->Start();if(FAILED(hr))return hr;
        // Preallocate; no allocations in the render loop.
        std::vector<float> block(8192*Channels);
        LinkedLimiter limiter;
        status=S_OK;active=true;heartbeat=GetTickCount();
        HRESULT result=S_OK;
        while(running){
            DWORD waited=WaitForSingleObject(event,100);
            if(waited==WAIT_TIMEOUT)continue;
            if(waited!=WAIT_OBJECT_0){result=E_FAIL;break;}
            UINT32 dynamic=0,n=0;
            hr=stream->BeginUpdatingAudioObjects(&dynamic,&n);if(FAILED(hr)){result=hr;break;}
            if(n>8192){stream->EndUpdatingAudioObjects();result=E_UNEXPECTED;break;}
            unsigned got=ring.Pop(block.data(),n);inputFrames+=got;if(got<n)underruns++;
            limitedFrames+=limiter.Process(block.data(),n);
            bool failed=false;
            for(unsigned c=0;c<Channels;c++){
                BYTE* bytes=nullptr;UINT32 count=0;
                hr=objects[c]->GetBuffer(&bytes,&count);
                if(FAILED(hr)||count<n*sizeof(float)){failed=true;result=FAILED(hr)?hr:E_UNEXPECTED;break;}
                float* dst=reinterpret_cast<float*>(bytes);float largest=0;
                for(unsigned f=0;f<n;f++){
                    float v=block[f*Channels+c];if(!std::isfinite(v))v=0;
                    if(std::abs(v)>1){clipped++;v=std::clamp(v,-1.f,1.f);}
                    dst[f]=v;largest=std::max(largest,std::abs(v));
                }
                float previous=peak[c].load();if(largest>previous)peak[c]=largest;
            }
            hr=stream->EndUpdatingAudioObjects();
            if(failed||FAILED(hr)){if(FAILED(hr))result=hr;break;}
            frames+=n;heartbeat=GetTickCount();
        }
        active=false;stream->Stop();return result;
    };
    HRESULT hr=work();active=false;running=false;if(FAILED(hr)||status==E_PENDING)status=hr;
    if(mmcss)AvRevertMmThreadCharacteristics(mmcss);if(event)CloseHandle(event);if(SUCCEEDED(com))CoUninitialize();
}
