#include "spatial.h"
#include "game_builds.hpp"
#include <xaudio2.h>
#include <x3daudio.h>
#include <xapo.h>
#include <MinHook.h>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <cstring>
#include <cstdio>
#include <new>
#include <intrin.h>

static SpatialOutput output;
static IXAudio2* gameEngine=nullptr;
static IXAudio2MasteringVoice* gameMaster=nullptr;
static IXAudio2SubmixVoice* captureBus=nullptr;
static BYTE* gameBase=nullptr;
static const GameBuild* activeBuild=nullptr;
static std::atomic<bool> initialized{false},enabled{false};
// 0: original prototype, 1: 0.5 directional, 2: source-width-aware immersive.
static std::atomic<int> mixProfile{2};
static std::atomic<DWORD> leaseDeadline{0};
static std::atomic<uint64_t> watchdogStops{0};
static HANDLE watchdogHandle=nullptr;
static std::atomic<uint64_t> interceptedCreates{0},redirected{0},elevated{0},failures{0},tapFrames{0};
static std::atomic<uint64_t> attachedCount{0},fallbacks{0},gameStops{0},gameFlushes{0};
static std::atomic<UINT32> operationId{0x60000000};
static std::atomic<HRESULT> lastError{S_OK};
static std::atomic<const char*> initStage{"not_started"};
static std::atomic<int> hookError{0};
static std::mutex stateMutex;
static std::mutex controlMutex;
// Slot lifetime follows a voice. Delay reuse long enough for buffered samples to drain.
struct SlotLease { IXAudio2Voice* owner=nullptr; ULONGLONG after=0; };
static SlotLease leases[LaneCount];
struct VoiceState {
    int lane=-1;
    Direction direction;
    DWORD directionTime=0;
    void ReleaseLane(){
        if(lane<0)return;
        leases[lane]={nullptr,GetTickCount64()+400};
        lane=-1;
    }
    std::vector<XAUDIO2_SEND_DESCRIPTOR> originalSends;
    IXAudio2Voice* dry=nullptr;
    std::array<float,8> originalMatrix{};
    std::unordered_map<IXAudio2Voice*,XAUDIO2_FILTER_PARAMETERS> immediateFilters;
    float x=0,y=0,z=1;
    DWORD positionTime=0;
    bool spatial=false,hasMatrix=false,muted=false,attached=false;
};
static std::unordered_map<IXAudio2Voice*,VoiceState> voices;
struct CalcContext{bool gotPosition=false;float x=0,y=0,z=0;DWORD time=0;};
static thread_local CalcContext pendingPosition;
static thread_local bool internalCreate=false;
template<class T> static T Read(const void* p,size_t offset){T result;std::memcpy(&result,static_cast<const BYTE*>(p)+offset,sizeof(T));return result;}
static void* Method(void* object,int slot){return (*reinterpret_cast<void***>(object))[slot];}

class CaptureEffect final:public IXAPO {
    std::atomic<ULONG> references{1};
    static bool Format(const WAVEFORMATEX* f){return f&&f->nChannels==output.ring.width&&f->nSamplesPerSec==48000&&f->wBitsPerSample==32&&(f->wFormatTag==WAVE_FORMAT_IEEE_FLOAT||f->wFormatTag==WAVE_FORMAT_EXTENSIBLE);}
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** p) override {if(!p)return E_POINTER;*p=nullptr;if(iid==__uuidof(IUnknown)||iid==__uuidof(IXAPO)){*p=static_cast<IXAPO*>(this);AddRef();return S_OK;}return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef() override{return ++references;}
    ULONG STDMETHODCALLTYPE Release() override{ULONG n=--references;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE GetRegistrationProperties(XAPO_REGISTRATION_PROPERTIES** out) override {
        if(!out)return E_POINTER;auto p=static_cast<XAPO_REGISTRATION_PROPERTIES*>(CoTaskMemAlloc(sizeof(XAPO_REGISTRATION_PROPERTIES)));if(!p)return E_OUTOFMEMORY;
        std::memset(p,0,sizeof(*p));p->clsid={0x56262a39,0x2cef,0x4d40,{0x8b,0xe1,0x2b,0xdf,0x8c,0x5c,0x75,0x20}};
        wcscpy_s(p->FriendlyName,L"Gears spatial capture");p->MajorVersion=1;
        p->Flags=XAPO_FLAG_CHANNELS_MUST_MATCH|XAPO_FLAG_FRAMERATE_MUST_MATCH|XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH|XAPO_FLAG_BUFFERCOUNT_MUST_MATCH|XAPO_FLAG_INPLACE_SUPPORTED;
        p->MinInputBufferCount=p->MaxInputBufferCount=p->MinOutputBufferCount=p->MaxOutputBufferCount=1;*out=p;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE IsInputFormatSupported(const WAVEFORMATEX* a,const WAVEFORMATEX* b,WAVEFORMATEX** closest) override{if(closest)*closest=nullptr;return Format(a)&&Format(b)?S_OK:XAPO_E_FORMAT_UNSUPPORTED;}
    HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(const WAVEFORMATEX* a,const WAVEFORMATEX* b,WAVEFORMATEX** closest) override{return IsInputFormatSupported(a,b,closest);}
    HRESULT STDMETHODCALLTYPE Initialize(const void*,UINT32) override{return S_OK;}
    void STDMETHODCALLTYPE Reset() override{}
    HRESULT STDMETHODCALLTYPE LockForProcess(UINT32 ni,const XAPO_LOCKFORPROCESS_PARAMETERS* in,UINT32 no,const XAPO_LOCKFORPROCESS_PARAMETERS* out) override{return ni==1&&no==1&&Format(in[0].pFormat)&&Format(out[0].pFormat)?S_OK:XAPO_E_FORMAT_UNSUPPORTED;}
    void STDMETHODCALLTYPE UnlockForProcess() override{}
    void STDMETHODCALLTYPE Process(UINT32 ni,const XAPO_PROCESS_BUFFER_PARAMETERS* in,UINT32 no,XAPO_PROCESS_BUFFER_PARAMETERS* out,BOOL) override {
        if(ni!=1||no!=1)return;
        unsigned n=in[0].ValidFrameCount;
        if(output.running){output.ring.Push(static_cast<const float*>(in[0].pBuffer),n,in[0].BufferFlags==XAPO_BUFFER_SILENT);tapFrames+=n;}
        out[0].ValidFrameCount=n;out[0].BufferFlags=XAPO_BUFFER_SILENT;
        // Explicitly zero as well; the capture branch must never feed the
        // original mastering voice, including when output is stopped.
        if(out[0].pBuffer)std::memset(out[0].pBuffer,0,static_cast<size_t>(n)*output.ring.width*sizeof(float));
    }
    UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 n) override{return n;}
    UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 n) override{return n;}
};

using CreateFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2*,IXAudio2SourceVoice**,const WAVEFORMATEX*,UINT32,float,IXAudio2VoiceCallback*,const XAUDIO2_VOICE_SENDS*,const XAUDIO2_EFFECT_CHAIN*);
using MatrixFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2Voice*,IXAudio2Voice*,UINT32,UINT32,const float*,UINT32);
using SendsFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2Voice*,const XAUDIO2_VOICE_SENDS*);
using DestroyFn=void(STDMETHODCALLTYPE*)(IXAudio2Voice*);
using GetMatrixFn=void(STDMETHODCALLTYPE*)(IXAudio2Voice*,IXAudio2Voice*,UINT32,UINT32,float*);
using SetOutFilterFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2Voice*,IXAudio2Voice*,const XAUDIO2_FILTER_PARAMETERS*,UINT32);
using GetOutFilterFn=void(STDMETHODCALLTYPE*)(IXAudio2Voice*,IXAudio2Voice*,XAUDIO2_FILTER_PARAMETERS*);
using StopFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2SourceVoice*,UINT32,UINT32);
using FlushFn=HRESULT(STDMETHODCALLTYPE*)(IXAudio2SourceVoice*);
using X3DFn=void(STDAPIVCALLTYPE*)(const BYTE*,const X3DAUDIO_LISTENER*,const X3DAUDIO_EMITTER*,UINT32,X3DAUDIO_DSP_SETTINGS*);
static CreateFn originalCreate=nullptr;
static MatrixFn originalMatrix=nullptr;
static SendsFn originalSends=nullptr;
static DestroyFn originalDestroy=nullptr;
static GetMatrixFn originalGetMatrix=nullptr;
static SetOutFilterFn originalSetOutFilter=nullptr;
static GetOutFilterFn originalGetOutFilter=nullptr;
static StopFn originalStop=nullptr;
static FlushFn originalFlush=nullptr;
static X3DFn originalX3D=nullptr;
static std::vector<void*> hooks;

static UINT32 NewOperation(){return ++operationId;}
struct SavedSend {IXAudio2Voice* destination;UINT32 channels;std::vector<float> matrix;bool filtered=false;XAUDIO2_FILTER_PARAMETERS filter{};};
// SetOutputVoices resets every send matrix. Snapshot and restore all sends,
// including reverb; only verified positioned sources get an extra branch.
static bool AttachTap(IXAudio2Voice* voice,VoiceState& state){
    if(state.attached)return true;
    std::vector<SavedSend> saved;
    for(auto send:state.originalSends){
        XAUDIO2_VOICE_DETAILS details{};send.pOutputVoice->GetVoiceDetails(&details);
        if(details.InputSampleRate!=48000||details.InputChannels>8)return false;
        SavedSend s{send.pOutputVoice,details.InputChannels,std::vector<float>(details.InputChannels)};
        originalGetMatrix(voice,s.destination,1,s.channels,s.matrix.data());
        s.filtered=(send.Flags&XAUDIO2_SEND_USEFILTER)!=0;
        if(s.filtered){
            auto cached=state.immediateFilters.find(s.destination);
            if(cached!=state.immediateFilters.end())s.filter=cached->second;
            else originalGetOutFilter(voice,s.destination,&s.filter);
        }
        saved.push_back(std::move(s));
    }
    auto sends=state.originalSends;sends.push_back({sends.front().Flags&XAUDIO2_SEND_USEFILTER,captureBus});
    XAUDIO2_VOICE_SENDS extra{static_cast<UINT32>(sends.size()),sends.data()};
    HRESULT hr=originalSends(voice,&extra);if(FAILED(hr)){fallbacks++;return false;}
    UINT32 op=NewOperation();float zero[CaptureWidth]{};
    bool ok=SUCCEEDED(originalMatrix(voice,captureBus,1,output.ring.width,zero,op));
    for(auto& s:saved){
        ok=SUCCEEDED(originalMatrix(voice,s.destination,1,s.channels,s.matrix.data(),op))&&ok;
        if(s.filtered)ok=SUCCEEDED(originalSetOutFilter(voice,s.destination,&s.filter,op))&&ok;
    }
    if(saved.front().filtered)ok=SUCCEEDED(originalSetOutFilter(voice,captureBus,&saved.front().filter,op))&&ok;
    hr=gameEngine->CommitChanges(op);ok=SUCCEEDED(hr)&&ok;
    if(!ok){
        XAUDIO2_VOICE_SENDS native{static_cast<UINT32>(state.originalSends.size()),state.originalSends.data()};
        originalSends(voice,&native);op=NewOperation();
        for(auto& s:saved){originalMatrix(voice,s.destination,1,s.channels,s.matrix.data(),op);if(s.filtered)originalSetOutFilter(voice,s.destination,&s.filter,op);}
        gameEngine->CommitChanges(op);fallbacks++;return false;
    }
    state.attached=true;attachedCount++;return true;
}
static HRESULT RoutePair(IXAudio2Voice* voice,VoiceState& state,const float* tap,const float* dry,UINT32 operation,bool muteNative=false){
    const bool own=operation==XAUDIO2_COMMIT_NOW;
    UINT32 op=own?NewOperation():operation;
    std::array<float,CaptureWidth> send{};
    std::copy_n(tap,Channels,send.begin());
    auto& bus=output.ring.bus;
    float distance=std::hypot(state.x,state.y,state.z);
    if(muteNative&&output.ring.width==CaptureWidth&&bus.capacity&&state.spatial&&distance>std::max(.0001f,output.mix.playerRadius)&&std::isfinite(distance)){
        float sum=0;
        for(unsigned c=0;c<Channels;c++)if(c!=3)sum+=tap[c]*tap[c];
        if(sum>1e-10f&&std::isfinite(sum)){
            if(state.lane<0){
                auto now=GetTickCount64();
                for(unsigned i=0;i<LaneCount;i++)if(!leases[i].owner&&leases[i].after<=now){
                    state.lane=static_cast<int>(i);leases[i].owner=voice;break;
                }
            }
            if(state.lane>=0){
                LaneState info;
                info.position=state.direction;
                info.priority=(1.f+.5f*std::max(0.f,state.direction.y))*(1.f+1.f/(1+distance));
                float gain=std::sqrt(sum);
                for(unsigned c=0;c<Channels;c++)if(c!=3){
                    info.bed[c]=tap[c]/gain;send[c]=0;
                }
                bus.state[state.lane].Publish(info);
                send[Channels+state.lane]=gain;
            }
        }
    }
    HRESULT a=originalMatrix(voice,captureBus,1,output.ring.width,send.data(),op);
    HRESULT b=originalMatrix(voice,state.dry,1,8,dry,op);
    bool failed=FAILED(a)||FAILED(b);
    if(failed){
        // Replace queued changes with a complete native fallback before
        // committing: never leave the dry path muted on a partial failure.
        float zero[CaptureWidth]{};
        originalMatrix(voice,captureBus,1,output.ring.width,zero,op);
        b=originalMatrix(voice,state.dry,1,8,state.originalMatrix.data(),op);
        state.muted=false;fallbacks++;
    }
    HRESULT commit=own?gameEngine->CommitChanges(op):S_OK;
    if(FAILED(commit)){lastError=commit;failures++;return commit;}
    if(!failed)state.muted=muteNative;
    return b;
}
static HRESULT DetachTap(IXAudio2Voice* voice,VoiceState& state){
    if(!state.attached)return S_OK;
    std::vector<SavedSend> saved;
    for(auto send:state.originalSends){
        XAUDIO2_VOICE_DETAILS details{};send.pOutputVoice->GetVoiceDetails(&details);
        SavedSend s{send.pOutputVoice,details.InputChannels,std::vector<float>(details.InputChannels)};
        originalGetMatrix(voice,s.destination,1,s.channels,s.matrix.data());
        s.filtered=(send.Flags&XAUDIO2_SEND_USEFILTER)!=0;
        if(s.filtered)originalGetOutFilter(voice,s.destination,&s.filter);
        if(s.destination==state.dry&&state.hasMatrix&&s.channels==8)std::copy_n(state.originalMatrix.begin(),8,s.matrix.begin());
        saved.push_back(std::move(s));
    }
    XAUDIO2_VOICE_SENDS native{static_cast<UINT32>(state.originalSends.size()),state.originalSends.data()};
    HRESULT hr=originalSends(voice,&native);if(FAILED(hr))return hr;
    UINT32 op=NewOperation();
    for(auto& s:saved){
        hr=originalMatrix(voice,s.destination,1,s.channels,s.matrix.data(),op);if(FAILED(hr))return hr;
        if(s.filtered){hr=originalSetOutFilter(voice,s.destination,&s.filter,op);if(FAILED(hr))return hr;}
    }
    hr=gameEngine->CommitChanges(op);
    if(SUCCEEDED(hr)){state.attached=false;state.muted=false;}
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreate(IXAudio2* engine,IXAudio2SourceVoice** out,const WAVEFORMATEX* format,UINT32 flags,float ratio,IXAudio2VoiceCallback* callback,const XAUDIO2_VOICE_SENDS* sends,const XAUDIO2_EFFECT_CHAIN* effects){
    if(internalCreate||engine!=gameEngine||!captureBus||!format||format->nChannels!=1||!sends||!sends->SendCount||sends->SendCount>8)
        return originalCreate(engine,out,format,flags,ratio,callback,sends,effects);
    HRESULT hr=originalCreate(engine,out,format,flags,ratio,callback,sends,effects);
    if(FAILED(hr)||!enabled)return hr;
    VoiceState state;state.originalSends.assign(sends->pSends,sends->pSends+sends->SendCount);state.dry=sends->pSends[0].pOutputVoice;
    {std::lock_guard lock(stateMutex);voices[*out]=std::move(state);}interceptedCreates++;return S_OK;
}
static HRESULT STDMETHODCALLTYPE HookSends(IXAudio2Voice* voice,const XAUDIO2_VOICE_SENDS* sends){
    std::lock_guard lock(stateMutex);auto it=voices.find(voice);
    if(it==voices.end())return originalSends(voice,sends);
    if(!sends||!sends->SendCount||sends->SendCount>8){HRESULT hr=originalSends(voice,sends);if(SUCCEEDED(hr)){it->second.ReleaseLane();voices.erase(it);}return hr;}
    HRESULT hr=originalSends(voice,sends);
    if(SUCCEEDED(hr)){
        it->second.ReleaseLane();it->second.directionTime=0;
        it->second.originalSends.assign(sends->pSends,sends->pSends+sends->SendCount);it->second.dry=sends->pSends[0].pOutputVoice;it->second.muted=false;
        it->second.hasMatrix=false;it->second.spatial=false;it->second.attached=false;it->second.immediateFilters.clear();
    }
    return hr;
}
static void STDMETHODCALLTYPE HookDestroy(IXAudio2Voice* voice){
    {std::lock_guard lock(stateMutex);auto it=voices.find(voice);if(it!=voices.end()){it->second.ReleaseLane();voices.erase(it);}}originalDestroy(voice);
}
static HRESULT STDMETHODCALLTYPE HookStop(IXAudio2SourceVoice* voice,UINT32 flags,UINT32 operation){
    {std::lock_guard lock(stateMutex);if(voices.contains(voice))gameStops++;}
    return originalStop(voice,flags,operation);
}
static HRESULT STDMETHODCALLTYPE HookFlush(IXAudio2SourceVoice* voice){
    {std::lock_guard lock(stateMutex);if(voices.contains(voice))gameFlushes++;}
    return originalFlush(voice);
}
static void STDMETHODCALLTYPE HookGetMatrix(IXAudio2Voice* voice,IXAudio2Voice* destination,UINT32 src,UINT32 dst,float* matrix){
    std::lock_guard lock(stateMutex);auto it=voices.find(voice);
    if(it!=voices.end()){
        auto& state=it->second;
        if(!destination&&state.originalSends.size()==1)destination=state.dry;
        if(destination==state.dry&&state.muted&&state.hasMatrix&&src==1&&dst==8){std::copy_n(state.originalMatrix.begin(),8,matrix);return;}
    }
    originalGetMatrix(voice,destination,src,dst,matrix);
}
static HRESULT STDMETHODCALLTYPE HookSetOutFilter(IXAudio2Voice* voice,IXAudio2Voice* destination,const XAUDIO2_FILTER_PARAMETERS* filter,UINT32 operation){
    std::lock_guard lock(stateMutex);auto it=voices.find(voice);
    if(it==voices.end())return originalSetOutFilter(voice,destination,filter,operation);
    auto& s=it->second;if(!destination&&s.originalSends.size()==1)destination=s.dry;
    if(!s.attached||destination!=s.dry){
        HRESULT hr=originalSetOutFilter(voice,destination,filter,operation);
        if(SUCCEEDED(hr)&&filter){if(operation==0)s.immediateFilters[destination]=*filter;else s.immediateFilters.erase(destination);}
        return hr;
    }
    bool own=operation==0;UINT32 op=own?NewOperation():operation;
    HRESULT hr=originalSetOutFilter(voice,destination,filter,op);
    if(SUCCEEDED(hr)&&FAILED(originalSetOutFilter(voice,captureBus,filter,op)))fallbacks++;
    if(own){HRESULT commit=gameEngine->CommitChanges(op);if(FAILED(commit))return commit;}
    return hr;
}
static void STDMETHODCALLTYPE HookGetOutFilter(IXAudio2Voice* voice,IXAudio2Voice* destination,XAUDIO2_FILTER_PARAMETERS* filter){
    std::lock_guard lock(stateMutex);auto it=voices.find(voice);
    if(it!=voices.end()&&!destination&&it->second.originalSends.size()==1)destination=it->second.dry;
    originalGetOutFilter(voice,destination,filter);
}
static void STDAPIVCALLTYPE HookX3D(const BYTE* instance,const X3DAUDIO_LISTENER* listener,const X3DAUDIO_EMITTER* emitter,UINT32 flags,X3DAUDIO_DSP_SETTINGS* dsp){
    const bool gameCall=activeBuild&&_ReturnAddress()==gameBase+activeBuild->spatial_call+6;
    originalX3D(instance,listener,emitter,flags,dsp);
    if(!gameCall||emitter->ChannelCount!=1||dsp->SrcChannelCount!=1)return;
    auto d=X3DAUDIO_VECTOR{emitter->Position.x-listener->Position.x,emitter->Position.y-listener->Position.y,emitter->Position.z-listener->Position.z};
    const auto& f=listener->OrientFront;const auto& u=listener->OrientTop;
    X3DAUDIO_VECTOR r{u.y*f.z-u.z*f.y,u.z*f.x-u.x*f.z,u.x*f.y-u.y*f.x};
    pendingPosition.x=d.x*r.x+d.y*r.y+d.z*r.z;
    pendingPosition.y=d.x*u.x+d.y*u.y+d.z*u.z;
    pendingPosition.z=d.x*f.x+d.y*f.y+d.z*f.z;
    pendingPosition.gotPosition=std::isfinite(pendingPosition.x)&&std::isfinite(pendingPosition.y)&&std::isfinite(pendingPosition.z);
    pendingPosition.time=GetTickCount();
}
static HRESULT STDMETHODCALLTYPE HookMatrix(IXAudio2Voice* voice,IXAudio2Voice* destination,UINT32 sourceChannels,UINT32 destChannels,const float* matrix,UINT32 op){
    const bool gameCall=activeBuild&&_ReturnAddress()==gameBase+activeBuild->matrix_call+6;
    CalcContext position;
    if(gameCall){position=pendingPosition;pendingPosition.gotPosition=false;}
    if(sourceChannels!=1||destChannels!=8||!matrix)return originalMatrix(voice,destination,sourceChannels,destChannels,matrix,op);
    std::lock_guard lock(stateMutex);auto it=voices.find(voice);
    if(it!=voices.end()&&!destination&&it->second.originalSends.size()==1)destination=it->second.dry;
    if(it==voices.end()||destination!=it->second.dry)return originalMatrix(voice,destination,sourceChannels,destChannels,matrix,op);
    auto& state=it->second;std::copy_n(matrix,8,state.originalMatrix.begin());state.hasMatrix=true;
    if(gameCall){state.spatial=position.gotPosition;state.x=position.x;state.y=position.y;state.z=position.z;state.positionTime=position.time;}
    bool route=gameCall&&enabled&&static_cast<LONG>(leaseDeadline.load()-GetTickCount())>0&&output.Healthy()&&state.spatial&&DWORD(GetTickCount()-state.positionTime)<100;
    float zero[CaptureWidth]{};
    if(route){
        if((!state.attached&&op!=0)||!AttachTap(voice,state))return originalMatrix(voice,destination,sourceChannels,destChannels,matrix,op);
        DWORD now=GetTickCount();
        float elapsed=state.directionTime?static_cast<float>(now-state.directionTime):100.f;
        bool valid=state.direction.Update(state.x,state.y,state.z,elapsed,output.mix.smoothingMs);
        state.directionTime=valid?now:0;
        Direction d=valid?state.direction:Direction{};
        const int profile=mixProfile.load();
        auto m=profile==2?ImmersiveMatrix(matrix,d.x,d.y,d.z):
               profile==1?HeightMatrix(matrix,d.x,d.y,d.z):LegacyHeightMatrix(matrix,d.x,d.y,d.z);
        if(output.mix.playerRadius>0&&std::hypot(state.x,state.y,state.z)<=output.mix.playerRadius)AnchorFront(m);
        float group=1,master=1;destination->GetVolume(&group);gameMaster->GetVolume(&master);
        if(!std::isfinite(group)||!std::isfinite(master))route=false;
        else {
            for(auto& value:m)value*=group*master;
            HRESULT hr=RoutePair(voice,state,m.data(),zero,op,true);
            if(SUCCEEDED(hr)&&state.muted){redirected++;if(m[8]+m[9]+m[10]+m[11]>0.000001f)elevated++;return hr;}
            if(FAILED(hr))return hr;
        }
    }
    if(state.attached){
        HRESULT hr=RoutePair(voice,state,zero,matrix,op);
        if(SUCCEEDED(hr)){state.ReleaseLane();state.directionTime=0;}
        return hr;
    }
    return originalMatrix(voice,destination,sourceChannels,destChannels,matrix,op);
}
static bool Hook(const char* name,void* target,void* replacement,void** original){
    initStage=name;
    MH_STATUS status=MH_CreateHook(target,replacement,original);
    if(status!=MH_OK){lastError=E_FAIL;hookError=status;return false;}hooks.push_back(target);return true;
}
static HRESULT Initialize(){
    initStage="verify_build";
    BYTE* module=nullptr;
    for(const auto& build:gameBuilds){
        module=reinterpret_cast<BYTE*>(GetModuleHandleW(build.module));
        if(module){activeBuild=&build;break;}
    }
    if(!module||!activeBuild)return E_FAIL;
    gameBase=module;
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE)return E_FAIL;
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(module+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE||nt->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64
       ||nt->OptionalHeader.SizeOfImage!=activeBuild->image_size
       ||nt->FileHeader.TimeDateStamp!=activeBuild->timestamp)return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if(std::memcmp(module+activeBuild->calc,activeBuild->calc_signature.data(),activeBuild->calc_signature.size())
       ||std::memcmp(module+activeBuild->master_setup,activeBuild->master_setup_signature.data(),activeBuild->master_setup_signature.size())
       ||std::memcmp(module+activeBuild->matrix_call,activeBuild->matrix_call_signature.data(),activeBuild->matrix_call_signature.size())
       ||std::memcmp(module+activeBuild->spatial_call,activeBuild->spatial_call_signature.data(),activeBuild->spatial_call_signature.size()))return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if(Read<UINT32>(module,activeBuild->channels)!=8||Read<UINT32>(module,activeBuild->mask)!=0x63f
       ||Read<UINT32>(module,activeBuild->rate)!=48000)return E_NOTIMPL;
    gameEngine=Read<IXAudio2*>(module,activeBuild->engine);gameMaster=Read<IXAudio2MasteringVoice*>(module,activeBuild->master);
    if(!gameEngine||!gameMaster)return E_POINTER;
    gameEngine->AddRef();
    // Keep native callback code resident until game exit. Stop restores audio
    // routing; unloading a DLL while XAudio2 may call its effect is unsafe.
    HMODULE pinned=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Initialize),&pinned);
    XAUDIO2_SEND_DESCRIPTOR masterSend{0,gameMaster};XAUDIO2_VOICE_SENDS sends{1,&masterSend};
    initStage="create_capture_bus";
    auto createBus=[&]()->HRESULT{
        auto effect=new(std::nothrow) CaptureEffect();if(!effect)return E_OUTOFMEMORY;
        XAUDIO2_EFFECT_DESCRIPTOR descriptor{effect,TRUE,output.ring.width};XAUDIO2_EFFECT_CHAIN chain{1,&descriptor};
        HRESULT result=gameEngine->CreateSubmixVoice(&captureBus,output.ring.width,48000,0,65535,&sends,&chain);
        effect->Release();return result;
    };
    HRESULT hr=createBus();
    if(FAILED(hr)&&output.ring.width!=Channels){output.ring.width=Channels;hr=createBus();}
    if(FAILED(hr))return hr;
    float zeros[CaptureWidth*8]{};captureBus->SetOutputMatrix(gameMaster,output.ring.width,8,zeros);
    WAVEFORMATEX format{};format.wFormatTag=WAVE_FORMAT_IEEE_FLOAT;format.nChannels=1;format.nSamplesPerSec=48000;format.wBitsPerSample=32;format.nBlockAlign=4;format.nAvgBytesPerSec=192000;
    initStage="create_probe_voice";
    IXAudio2SourceVoice* probe=nullptr;internalCreate=true;hr=gameEngine->CreateSourceVoice(&probe,&format);internalCreate=false;if(FAILED(hr))return hr;
    void* matrix=Method(probe,16);void* getMatrix=Method(probe,17);void* setFilter=Method(probe,10);void* getFilter=Method(probe,11);void* setSends=Method(probe,1);void* destroy=Method(probe,18);void* stop=Method(probe,20);void* flush=Method(probe,22);probe->DestroyVoice();
    auto x3d=reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"xaudio2_9redist.dll"),"X3DAudioCalculate"));if(!x3d)return E_NOINTERFACE;
    initStage="initialize_hooks";auto initResult=MH_Initialize();if(initResult!=MH_OK){hookError=initResult;return E_FAIL;}
    bool ok=Hook("hook_create_voice",Method(gameEngine,5),reinterpret_cast<void*>(&HookCreate),reinterpret_cast<void**>(&originalCreate))
        &&Hook("hook_matrix",matrix,reinterpret_cast<void*>(&HookMatrix),reinterpret_cast<void**>(&originalMatrix))
        &&Hook("hook_sends",setSends,reinterpret_cast<void*>(&HookSends),reinterpret_cast<void**>(&originalSends))
        &&Hook("hook_destroy",destroy,reinterpret_cast<void*>(&HookDestroy),reinterpret_cast<void**>(&originalDestroy))
        &&Hook("hook_get_matrix",getMatrix,reinterpret_cast<void*>(&HookGetMatrix),reinterpret_cast<void**>(&originalGetMatrix))
        &&Hook("hook_set_output_filter",setFilter,reinterpret_cast<void*>(&HookSetOutFilter),reinterpret_cast<void**>(&originalSetOutFilter))
        &&Hook("hook_get_output_filter",getFilter,reinterpret_cast<void*>(&HookGetOutFilter),reinterpret_cast<void**>(&originalGetOutFilter))
        &&Hook("hook_stop",stop,reinterpret_cast<void*>(&HookStop),reinterpret_cast<void**>(&originalStop))
        &&Hook("hook_flush",flush,reinterpret_cast<void*>(&HookFlush),reinterpret_cast<void**>(&originalFlush))
        &&Hook("hook_x3d",x3d,reinterpret_cast<void*>(&HookX3D),reinterpret_cast<void**>(&originalX3D));
    if(!ok){for(auto address:hooks)MH_RemoveHook(address);hooks.clear();return E_FAIL;}
    initStage="enable_hooks";
    for(auto address:hooks)if(MH_QueueEnableHook(address)!=MH_OK)return E_FAIL;
    auto applied=MH_ApplyQueued();if(applied!=MH_OK){hookError=applied;return E_FAIL;}
    initStage="initialized";initialized=true;return S_OK;
}
// Caller holds controlMutex. Restore dry sends before stopping the renderer.
static HRESULT StopInternal(){
    enabled=false;
    HRESULT result=S_OK;
    {std::lock_guard lock(stateMutex);
     for(auto& [voice,state]:voices){
        HRESULT hr=DetachTap(voice,state);
        if(FAILED(hr)){failures++;lastError=hr;result=hr;}
     }
     if(SUCCEEDED(result)){voices.clear();for(auto& lease:leases)lease={};}}
    output.Stop();return result;
}
static DWORD WINAPI Watchdog(void*){
    for(;;){
        Sleep(250);
        if((output.running&&static_cast<LONG>(leaseDeadline.load()-GetTickCount())<=0)||(enabled&&!output.Healthy())){
            std::lock_guard control(controlMutex);
            if((output.running&&static_cast<LONG>(leaseDeadline.load()-GetTickCount())<=0)||(enabled&&!output.Healthy())){
                watchdogStops++;StopInternal();
            }
        }
    }
}
extern "C" __declspec(dllexport) int BridgeHeartbeat(){leaseDeadline=GetTickCount()+8000;return 0;}
extern "C" __declspec(dllexport) int BridgeSetProfile(int profile){
    if(profile<0||profile>2)return E_INVALIDARG;
    mixProfile=profile;return S_OK;
}
extern "C" __declspec(dllexport) int BridgeStart(int apply){
    std::lock_guard control(controlMutex);
    if(output.running||enabled)return HRESULT_FROM_WIN32(ERROR_BUSY);
    if(!initialized){
        output.mix.Load(true);
        output.ring.width=output.mix.objectLimit?CaptureWidth:Channels;
        HRESULT hr=Initialize();if(FAILED(hr)){lastError=hr;return hr;}}
    if(!watchdogHandle){watchdogHandle=CreateThread(nullptr,0,Watchdog,nullptr,0,nullptr);if(!watchdogHandle)return HRESULT_FROM_WIN32(GetLastError());}
    BridgeHeartbeat();
    if(!output.Start()){lastError=output.status.load();output.Stop();return output.status;}
    BridgeHeartbeat();enabled=apply!=0;return S_OK;
}
extern "C" __declspec(dllexport) int BridgeStop(){
    std::lock_guard control(controlMutex);return StopInternal();
}
extern "C" __declspec(dllexport) const char* BridgeStatus(){
    static thread_local char buffer[4096];size_t tracked=0,spatial=0,muted=0;
    {std::lock_guard lock(stateMutex);tracked=voices.size();for(auto& [v,s]:voices){if(s.spatial)spatial++;if(s.muted)muted++;}}
    std::snprintf(buffer,sizeof(buffer),"{\"initialized\":%s,\"enabled\":%s,\"spatial_active\":%s,\"stream_hresult\":\"0x%08lx\",\"last_hresult\":\"0x%08lx\",\"tracked_voices\":%llu,\"positioned_voices\":%llu,\"muted_originals\":%llu,\"created\":%llu,\"redirected_updates\":%llu,\"height_updates\":%llu,\"failures\":%llu,\"tap_frames\":%llu,\"render_frames\":%llu,\"input_frames\":%llu,\"underruns\":%llu,\"overflow_frames\":%llu,\"clipped_samples\":%llu,\"peaks\":[%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f]}",
        initialized?"true":"false",enabled?"true":"false",output.active?"true":"false",static_cast<unsigned long>(output.status.load()),static_cast<unsigned long>(lastError.load()),static_cast<unsigned long long>(tracked),static_cast<unsigned long long>(spatial),static_cast<unsigned long long>(muted),interceptedCreates.load(),redirected.load(),elevated.load(),failures.load(),tapFrames.load(),output.frames.load(),output.inputFrames.load(),output.underruns.load(),output.ring.overflows.load(),output.clipped.load(),
        output.peak[0].load(),output.peak[1].load(),output.peak[2].load(),output.peak[3].load(),output.peak[4].load(),output.peak[5].load(),output.peak[6].load(),output.peak[7].load(),output.peak[8].load(),output.peak[9].load(),output.peak[10].load(),output.peak[11].load());
    size_t end=std::strlen(buffer);if(end>0)std::snprintf(buffer+end-1,sizeof(buffer)-end+1,",\"init_stage\":\"%s\",\"hook_error\":%d,\"version\":\"0.9-preview\",\"profile\":\"%s\",\"limited_frames\":%llu,\"watchdog_stops\":%llu,\"attached_total\":%llu,\"fallbacks\":%llu,\"game_stops\":%llu,\"game_flushes\":%llu,\"queued_frames\":%llu,\"peak_queued_frames\":%llu}",initStage.load(),hookError.load(),mixProfile==2?"immersive":mixProfile==1?"directional":"legacy",output.limitedFrames.load(),watchdogStops.load(),attachedCount.load(),fallbacks.load(),gameStops.load(),gameFlushes.load(),output.ring.Queued(),output.ring.peakQueued.load());
    end=std::strlen(buffer);
    if(end)std::snprintf(buffer+end-1,sizeof(buffer)-end+1,",\"object_capacity\":%u,\"active_objects\":%u,\"peak_objects\":%u,\"object_fallback_frames\":%llu}",
        output.ring.bus.capacity.load(),output.ring.bus.active.load(),output.ring.bus.peakActive.load(),output.ring.bus.fallbackFrames.load());
    return buffer;
}
// Run in a separate test process only. The mastering voice is muted, so this
// validates real XAudio2 -> 12-channel submix -> XAPO without audible output.
extern "C" __declspec(dllexport) int BridgeSelfTest(){
    if(GetModuleHandleW(L"GOWDE-WinGDK.exe")||GetModuleHandleW(L"GOWDE-Steam.exe"))return E_ACCESSDENIED;
    HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if(FAILED(com))return com;
    IXAudio2* engine=nullptr;IXAudio2MasteringVoice* master=nullptr;IXAudio2SubmixVoice* bus=nullptr;IXAudio2SourceVoice* source=nullptr;
    auto run=[&]()->HRESULT{
        HMODULE module=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!module)return HRESULT_FROM_WIN32(GetLastError());
        using CreateEngine=HRESULT(WINAPI*)(IXAudio2**,UINT32,XAUDIO2_PROCESSOR);
        auto create=reinterpret_cast<CreateEngine>(GetProcAddress(module,"XAudio2Create"));if(!create)return E_NOINTERFACE;
        HRESULT hr=create(&engine,0,XAUDIO2_DEFAULT_PROCESSOR);if(FAILED(hr))return hr;
        hr=engine->CreateMasteringVoice(&master);if(FAILED(hr))return hr;master->SetVolume(0);
        auto effect=new CaptureEffect();XAUDIO2_EFFECT_DESCRIPTOR descriptor{effect,TRUE,Channels};XAUDIO2_EFFECT_CHAIN chain{1,&descriptor};
        XAUDIO2_SEND_DESCRIPTOR target{0,master};XAUDIO2_VOICE_SENDS sends{1,&target};
        hr=engine->CreateSubmixVoice(&bus,Channels,48000,0,65535,&sends,&chain);effect->Release();if(FAILED(hr))return hr;
        WAVEFORMATEX format{};format.wFormatTag=WAVE_FORMAT_IEEE_FLOAT;format.nChannels=1;format.nSamplesPerSec=48000;format.wBitsPerSample=32;format.nBlockAlign=4;format.nAvgBytesPerSec=192000;
        target.pOutputVoice=bus;hr=engine->CreateSourceVoice(&source,&format,0,2,nullptr,&sends,nullptr);if(FAILED(hr))return hr;
        float original[8]={1,0,0,0,0,0,0,0};auto matrix=ImmersiveMatrix(original,-1,2,1);
        hr=source->SetOutputMatrix(bus,1,Channels,matrix.data());if(FAILED(hr))return hr;
        std::vector<float> samples(4800);for(unsigned i=0;i<samples.size();i++)samples[i]=.02f*std::sin(float(i)*6.2831853f*440.f/48000.f);
        XAUDIO2_BUFFER buffer{};buffer.AudioBytes=static_cast<UINT32>(samples.size()*sizeof(float));buffer.pAudioData=reinterpret_cast<const BYTE*>(samples.data());buffer.LoopCount=XAUDIO2_LOOP_INFINITE;
        output.running=true;hr=source->SubmitSourceBuffer(&buffer);if(FAILED(hr))return hr;
        hr=source->Start();if(FAILED(hr))return hr;Sleep(150);
        std::vector<float> received(4096*Channels);unsigned n=output.ring.Pop(received.data(),4096);
        source->Stop();source->FlushSourceBuffers();
        float top=0,back=0;for(unsigned i=0;i<n;i++){top=std::max(top,std::abs(received[i*Channels+8]));back=std::max(back,std::abs(received[i*Channels+10]));}
        // The source's buffer lifetime extends until voice destruction below.
        source->DestroyVoice();source=nullptr;
        return n>0&&top>.001f&&back<top?S_OK:E_FAIL;
    };
    HRESULT hr=run();if(source)source->DestroyVoice();if(bus)bus->DestroyVoice();if(master)master->DestroyVoice();if(engine)engine->Release();output.running=false;CoUninitialize();return hr;
}
// Isolated, inaudible integration test of the actual XAudio2 graph changes.
extern "C" __declspec(dllexport) int BridgeRoutingSelfTest(){
    if(GetModuleHandleW(L"GOWDE-WinGDK.exe")||GetModuleHandleW(L"GOWDE-Steam.exe"))return E_ACCESSDENIED;
    HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(FAILED(com))return com;
    IXAudio2* engine=nullptr;IXAudio2MasteringVoice* master=nullptr;
    IXAudio2SubmixVoice* wet=nullptr;IXAudio2SourceVoice* source=nullptr;
    auto run=[&]()->HRESULT{
        HMODULE module=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module)return HRESULT_FROM_WIN32(GetLastError());
        auto create=reinterpret_cast<HRESULT(WINAPI*)(IXAudio2**,UINT32,XAUDIO2_PROCESSOR)>(GetProcAddress(module,"XAudio2Create"));
        HRESULT hr=create(&engine,0,XAUDIO2_DEFAULT_PROCESSOR);if(FAILED(hr))return hr;
        hr=engine->CreateMasteringVoice(&master,8,48000);if(FAILED(hr))return hr;master->SetVolume(0);
        gameEngine=engine;gameMaster=master;
        output.ring.width=CaptureWidth;
        auto effect=new CaptureEffect();XAUDIO2_EFFECT_DESCRIPTOR descriptor{effect,TRUE,CaptureWidth};XAUDIO2_EFFECT_CHAIN chain{1,&descriptor};
        XAUDIO2_SEND_DESCRIPTOR target{0,master};XAUDIO2_VOICE_SENDS sends{1,&target};
        hr=engine->CreateSubmixVoice(&captureBus,CaptureWidth,48000,0,65535,&sends,&chain);effect->Release();if(FAILED(hr))return hr;
        hr=engine->CreateSubmixVoice(&wet,2,48000,0,0,&sends);if(FAILED(hr))return hr;
        WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT,1,48000,192000,4,32,0};
        hr=engine->CreateSourceVoice(&source,&format,0,2,nullptr,&sends);if(FAILED(hr))return hr;
        originalCreate=reinterpret_cast<CreateFn>(Method(engine,5));
        originalMatrix=reinterpret_cast<MatrixFn>(Method(source,16));
        originalGetMatrix=reinterpret_cast<GetMatrixFn>(Method(source,17));
        originalSends=reinterpret_cast<SendsFn>(Method(source,1));
        originalSetOutFilter=reinterpret_cast<SetOutFilterFn>(Method(source,10));
        originalGetOutFilter=reinterpret_cast<GetOutFilterFn>(Method(source,11));
        source->DestroyVoice();source=nullptr;enabled=true;
        initStage="test_native_single_send";
        hr=HookCreate(engine,&source,&format,0,2,nullptr,&sends,nullptr);if(FAILED(hr))return hr;
        float dry[8]={1,0,0,0,0,0,0,0};
        if(voices.at(source).attached||FAILED(source->SetOutputMatrix(nullptr,1,8,dry)))return E_FAIL;
        voices.erase(source);source->DestroyVoice();source=nullptr;
        XAUDIO2_SEND_DESCRIPTOR targets[2]={{XAUDIO2_SEND_USEFILTER,master},{XAUDIO2_SEND_USEFILTER,wet}};
        sends={2,targets};hr=HookCreate(engine,&source,&format,0,2,nullptr,&sends,nullptr);if(FAILED(hr))return hr;
        float reverb[2]={.25f,.125f};source->SetOutputMatrix(master,1,8,dry);source->SetOutputMatrix(wet,1,2,reverb);
        XAUDIO2_FILTER_PARAMETERS filter{LowPassFilter,.4f,.75f};HookSetOutFilter(source,wet,&filter,0);
        auto& state=voices.at(source);state.hasMatrix=true;std::copy_n(dry,8,state.originalMatrix.begin());
        initStage="test_attach_preserves_wet";
        if(!AttachTap(source,state))return E_FAIL;
        Sleep(25);
        float actual[8]{};originalGetMatrix(source,wet,1,2,actual);
        XAUDIO2_FILTER_PARAMETERS actualFilter{};source->GetOutputFilterParameters(wet,&actualFilter);
        if(actual[0]!=reverb[0]||actual[1]!=reverb[1]){
            std::printf("Wet preservation: matrix %.8f %.8f, filter %.8f (expected %.8f)\n",actual[0],actual[1],actualFilter.Frequency,filter.Frequency);return E_FAIL;
        }
        auto height=ImmersiveMatrix(dry,-1,2,1);float zero[CaptureWidth]{};
        initStage="test_atomic_pair";
        hr=RoutePair(source,state,height.data(),zero,0,true);if(FAILED(hr)||!state.muted)return E_FAIL;
        originalGetMatrix(source,master,1,8,actual);for(float value:actual)if(value!=0)return E_FAIL;
        HookGetMatrix(source,master,1,8,actual);if(actual[0]!=1)return E_FAIL;
        std::vector<float> samples(4800);for(unsigned i=0;i<samples.size();i++)samples[i]=.02f*std::sin(float(i)*6.2831853f*440.f/48000.f);
        XAUDIO2_BUFFER buffer{};buffer.AudioBytes=static_cast<UINT32>(samples.size()*sizeof(float));buffer.pAudioData=reinterpret_cast<const BYTE*>(samples.data());buffer.LoopCount=XAUDIO2_LOOP_INFINITE;
        output.ring.Discard();output.running=true;source->SubmitSourceBuffer(&buffer);source->Start();Sleep(150);
        source->GetOutputFilterParameters(wet,&actualFilter);
        if(std::abs(actualFilter.Frequency-filter.Frequency)>.00001f){source->Stop();source->FlushSourceBuffers();return E_FAIL;}
        std::vector<float> received(4096*Channels);unsigned frames=output.ring.Pop(received.data(),4096);float peak=0;
        for(unsigned f=0;f<frames;f++)peak=std::max(peak,std::abs(received[f*Channels+8]));
        source->Stop();source->FlushSourceBuffers();output.running=false;
        if(peak<.001f)return E_FAIL;
        initStage="test_mono_isolation";
        output.ring.bus.capacity=1;state.spatial=true;state.z=1;
        hr=RoutePair(source,state,height.data(),zero,0,true);
        if(FAILED(hr)||state.lane<0)return E_FAIL;
        Sleep(35);output.ring.Discard();auto offset=output.ring.read.load();
        output.running=true;
        if(FAILED(source->SubmitSourceBuffer(&buffer))||FAILED(source->Start()))return E_FAIL;
        Sleep(110);source->Stop();source->FlushSourceBuffers();output.running=false;
        initStage="verify_isolation";frames=output.ring.Pop(received.data(),4096);peak=0;
        for(unsigned i=0;i<frames;i++){
            float mono=output.ring.bus.pcm[((offset+i)%AudioRing::Capacity)*LaneCount+state.lane];
            // XAudio2 interpolates the old matrix during the first quantum.
            // Check for duplication throughout and full isolation after 10 ms.
            float bed=0;
            for(unsigned c=0;c<Channels;c++)bed+=received[i*Channels+c]*received[i*Channels+c];
            if(std::sqrt(bed)+std::abs(mono)>.0201f)return E_FAIL;
            if(i>=480){
                if(bed>1e-10f)return E_FAIL;
                peak=std::max(peak,std::abs(mono));
            }
        }
        if(peak<.001f)return E_FAIL;
        state.ReleaseLane();output.ring.bus.capacity=0;
        initStage="test_detach_restores_native";
        hr=DetachTap(source,state);if(FAILED(hr)||state.attached||state.muted)return E_FAIL;
        originalGetMatrix(source,master,1,8,actual);if(actual[0]!=1)return E_FAIL;
        originalGetMatrix(source,wet,1,2,actual);if(actual[0]!=.25f||actual[1]!=.125f)return E_FAIL;
        voices.erase(source);source->DestroyVoice();source=nullptr;
        sends={1,&target};hr=HookCreate(engine,&source,&format,0,2,nullptr,&sends,nullptr);if(FAILED(hr))return hr;
        auto& single=voices.at(source);single.hasMatrix=true;std::copy_n(dry,8,single.originalMatrix.begin());
        if(!AttachTap(source,single))return E_FAIL;
        initStage="test_null_target_and_stop";
        HookGetMatrix(source,nullptr,1,8,actual);
        hr=StopInternal();if(FAILED(hr)||FAILED(source->SetOutputMatrix(nullptr,1,8,dry)))return E_FAIL;
        initStage="self_test_passed";return S_OK;
    };
    HRESULT hr=run();enabled=false;output.running=false;
    if(source){source->Stop();source->DestroyVoice();}voices.clear();
    if(wet)wet->DestroyVoice();if(captureBus){captureBus->DestroyVoice();captureBus=nullptr;}
    if(master)master->DestroyVoice();if(engine)engine->Release();gameEngine=nullptr;gameMaster=nullptr;
    output.ring.width=Channels;output.ring.bus.capacity=0;
    CoUninitialize();return hr;
}
BOOL WINAPI DllMain(HINSTANCE,DWORD,LPVOID){return TRUE;}
