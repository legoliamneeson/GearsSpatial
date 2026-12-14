#include "spatial.h"
#include <iostream>
#include <cassert>
#include <vector>
#include <memory>
#include <limits>
#include <x3daudio.h>

static void Require(bool condition,const char* name){if(!condition){std::cerr<<"FAIL "<<name<<"\n";std::exit(1);}}
static float Energy(const std::array<float,Channels>& m,unsigned first=0,unsigned last=Channels){
    float result=0;for(unsigned c=first;c<last;c++)result+=m[c]*m[c];return result;
}
static void CheckImmersive(){
    constexpr float pi=3.14159265358979323846f;
    auto direction=[&](float degrees){return std::array<float,3>{0,std::sin(degrees*pi/180.f),std::cos(degrees*pi/180.f)};};
    float narrow[8]={0,1,0,.2f,0,0,0,0};
    float wide[8]={.5f,.5f,0,.2f,.5f,.5f,0,0};
    const auto d=direction(55);
    auto point=ImmersiveMatrix(narrow,d[0],d[1],d[2]),area=ImmersiveMatrix(wide,d[0],d[1],d[2]);
    Require(point[9]>.999f&&point[8]==0&&point[10]==0&&point[11]==0,"immersive corner retains focus");
    for(unsigned c=8;c<Channels;c++)Require(std::abs(area[c]-.5f)<1e-6f,"immersive retains native area-source spread");
    float center[8]={0,0,1,0,0,0,0,0},side[8]={0,0,0,0,0,0,1,0};
    auto front=ImmersiveMatrix(center,0,1,1),left=ImmersiveMatrix(side,0,1,1);
    Require(front[8]>0&&front[9]>0&&front[10]==0&&front[11]==0,"immersive native center maps to front pair");
    Require(left[8]>0&&left[10]>0&&left[9]==0&&left[11]==0,"immersive native side maps to side pair");
    auto below=ImmersiveMatrix(narrow,0,-1,1),floor=ImmersiveMatrix(narrow,0,0,1),zero=ImmersiveMatrix(narrow,0,0,0);
    for(unsigned c=0;c<8;c++)Require(below[c]==narrow[c]&&floor[c]==narrow[c]&&zero[c]==narrow[c],"immersive floor/below/zero keep native matrix");
    float lastHeight=-1;std::array<float,Channels> previous{};
    for(int e=-9000;e<=9000;e++){
        auto pos=direction(e*.01f);auto m=ImmersiveMatrix(wide,pos[0],pos[1],pos[2]);
        Require(std::abs(Energy(m)-1.04f)<.00001f&&m[3]==.2f,"immersive vertical energy and LFE");
        const auto h=Energy(m,8);Require(h+.000001f>=lastHeight,"immersive height energy monotonic");lastHeight=h;
        if(e>-9000)for(unsigned c=0;c<Channels;c++)Require(std::abs(m[c]-previous[c])<.001f,"immersive continuous elevation");
        previous=m;
    }
    auto old=HeightMatrix(narrow,0,1,1),now=ImmersiveMatrix(narrow,0,1,1);
    Require(Energy(now,8)>Energy(old,8)&&std::abs(Energy(now)-Energy(old))<.00001f,"immersive moves energy into height without overall boost");
    // Use the real Microsoft panner, not synthetic fixtures alone. Its native
    // matrices encode width from InnerRadius, InnerRadiusAngle and elevation.
    HMODULE module=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    Require(module!=nullptr,"load Microsoft X3DAudio");
    auto init=reinterpret_cast<decltype(&X3DAudioInitialize)>(GetProcAddress(module,"X3DAudioInitialize"));
    auto calc=reinterpret_cast<decltype(&X3DAudioCalculate)>(GetProcAddress(module,"X3DAudioCalculate"));
    Require(init&&calc,"Microsoft X3DAudio entry points");
    X3DAUDIO_HANDLE handle{};Require(SUCCEEDED(init(0x63f,X3DAUDIO_SPEED_OF_SOUND,handle)),"initialize native 7.1 panner");
    X3DAUDIO_LISTENER listener{};listener.OrientFront={0,0,1};listener.OrientTop={0,1,0};
    X3DAUDIO_EMITTER emitter{};emitter.OrientFront={0,0,1};emitter.OrientTop={0,1,0};emitter.ChannelCount=1;
    emitter.CurveDistanceScaler=1;emitter.DopplerScaler=1;
    float native[8]{};X3DAUDIO_DSP_SETTINGS dsp{};dsp.SrcChannelCount=1;dsp.DstChannelCount=8;dsp.pMatrixCoefficients=native;
    uint64_t cases=0;
    for(float radius:{0.f,.25f,2.f})for(float angle:{0.f,pi/4.f})for(int el=-90;el<=90;el+=2){
        emitter.InnerRadius=radius;emitter.InnerRadiusAngle=angle;
        std::array<float,Channels> prev{};std::array<float,Channels> first{};
        for(int az=-180;az<=180;az++){
            float e=el*pi/180.f,a=az*pi/180.f;
            emitter.Position={std::cos(e)*std::sin(a),std::sin(e),std::cos(e)*std::cos(a)};
            calc(handle,&listener,&emitter,X3DAUDIO_CALCULATE_MATRIX,&dsp);
            auto m=ImmersiveMatrix(native,emitter.Position.x,emitter.Position.y,emitter.Position.z);
            float expected=0;for(float v:native)expected+=v*v;
            Require(std::abs(Energy(m)-expected)<.00002f,"native X3DAudio spread/elevation retains energy");
            Require(m[3]==native[3],"native X3DAudio LFE retained");
            for(float v:m)Require(std::isfinite(v),"native X3DAudio output finite");
            if(el<=4)for(unsigned c=0;c<8;c++)Require(m[c]==native[c],"native X3DAudio floor stays exact");
            if(az==-180)first=m;
            if(az>-180)for(unsigned c=0;c<Channels;c++)Require(std::abs(m[c]-prev[c])<.04f,"native X3DAudio azimuth continuity");
            prev=m;cases++;
        }
        for(unsigned c=0;c<Channels;c++)Require(std::abs(first[c]-prev[c])<.0001f,"native rear-seam continuity");
    }
    FreeLibrary(module);
    std::cout<<"PASS: immersive width/center/side mapping, elevation continuity, no level boost, "<<cases<<" real X3DAudio spread cases\n";
}
int main(int argc,char** argv){
    CheckImmersive();
    {
        MixSettings mix;
        BedProcessor bed;
        std::array<float,Channels> src{.4f,.4f,.2f,.3f,.2f,.1f,.4f,.4f,.1f,.2f,.3f,.4f};
        auto a=src;
        bed.Process(a.data(),1,mix);
        Require(a==src,"neutral controls preserve native mix");
        mix.center=.18f;mix.ambience=.3f;mix.front=1.5f;mix.rear=.5f;
        bed.Process(a.data(),1,mix);
        Require(a[2]==src[2]&&a[3]==src[3]&&a[8]==.15f&&a[11]==.2f,"native center and heights take precedence");
        bed={};a={.4f,.4f,0,.25f,.4f,.4f,.2f,.2f};
        bed.Process(a.data(),1,mix);
        Require(a[2]>0&&a[8]>0&&a[10]>0&&a[3]==.25f,"ambience and center recovery");
        float power=Energy(a);AnchorFront(a);
        Require(a[0]==a[1]&&a[3]==.25f&&a[10]==0&&std::abs(Energy(a)-power)<.00001f,"player anchor preserves energy");
        Direction direction;
        direction.Update(1,0,0,10,25);
        Require(direction.x>0&&direction.x<1&&direction.z>0,"smooth turn");
        direction.Update(-1,0,0,101,25);
        Require(direction.x==-1&&direction.z==0,"stale directions reset");
        float mono=2;float* extra[]={&mono};
        a={.5f};LinkedLimiter limiter;
        limiter.Process(a.data(),1,.8f,extra,1);
        Require(std::abs(mono-.8f)<.0001f&&std::abs(a[0]-.2f)<.0001f,"linked object and bed limiting");
    }
    float src[8]={.6f,.8f,0,.2f,0,0,0,0};
    auto floor=HeightMatrix(src,0,0,1),front=HeightMatrix(src,0,1,1),back=HeightMatrix(src,0,1,-1),overhead=HeightMatrix(src,0,1,0);
    Require(floor[0]==src[0]&&floor[8]==0,"horizontal unchanged");
    Require(front[8]>0&&front[9]>0&&front[10]<1e-6f&&front[11]<1e-6f,"front overhead routing");
    Require(back[10]>0&&back[11]>0&&back[8]<1e-6f&&back[9]<1e-6f,"rear overhead routing");
    float energy=0;for(float v:overhead)energy+=v*v;
    Require(std::abs(energy-1.04f)<.0001f,"energy and LFE preserved");
    auto below=HeightMatrix(src,0,-1,1);Require(below[0]==src[0]&&below[8]==0,"below does not become overhead");
    auto diagonal=HeightMatrix(src,1,2,1);
    Require(diagonal[9]>.9f&&diagonal[8]<1e-6f&&diagonal[10]<1e-6f&&diagonal[11]<1e-6f,"diagonal focuses on matching height speaker");
    auto left=HeightMatrix(src,-1,1,0),right=HeightMatrix(src,1,1,0);
    Require(left[8]>0&&left[10]>0&&left[9]<1e-6f&&left[11]<1e-6f,"left height routing");
    Require(right[9]>0&&right[11]>0&&right[8]<1e-6f&&right[10]<1e-6f,"right height routing");
    for(unsigned c=8;c<12;c++)Require(std::abs(overhead[c]-.5f)<1e-6f,"zenith centered");
    const auto poleA=HeightMatrix(src,.0001f,1,.0001f),poleB=HeightMatrix(src,-.0001f,1,-.0001f);
    for(unsigned c=0;c<Channels;c++)Require(std::abs(poleA[c]-poleB[c])<.001f,"no azimuth flip at zenith");
    // Sweep the whole sphere. Check energy, symmetry, absence of invalid
    // values, and continuity at the rear seam and adjacent-speaker edges.
    constexpr float pi=3.14159265358979323846f;
    for(int el=-90;el<=90;el++){
        std::array<float,Channels> previous{};
        for(int az=-1800;az<=1800;az++){
            const float e=el*pi/180.f,a=az*pi/1800.f;
            auto m=HeightMatrix(src,std::cos(e)*std::sin(a),std::sin(e),std::cos(e)*std::cos(a));
            float total=0;for(float v:m){Require(std::isfinite(v),"finite sphere sweep");total+=v*v;}
            Require(std::abs(total-1.04f)<.0001f,"energy invariant sphere sweep");
            Require(m[3]==src[3],"LFE invariant sphere sweep");
            if(az>-1800)for(unsigned c=0;c<Channels;c++)Require(std::abs(m[c]-previous[c])<.005f,"continuous azimuth sweep");
            previous=m;
        }
    }
    LinkedLimiter limiter;std::vector<float> overload(512*Channels,0);
    for(unsigned f=0;f<512;f++){overload[f*Channels]=2;overload[f*Channels+1]=-1;}
    Require(limiter.Process(overload.data(),512)==512,"limiter detects overload");
    for(unsigned f=0;f<512;f++){
        Require(std::abs(overload[f*Channels])<=.980001f,"limiter avoids hard clipping");
        Require(std::abs(overload[f*Channels]+2*overload[f*Channels+1])<1e-6f,"limiter preserves channel balance");
    }
    LinkedLimiter unity;float quiet[Channels]{.2f,-.1f};unity.Process(quiet,1);
    Require(quiet[0]==.2f&&quiet[1]==-.1f,"limiter leaves normal audio unchanged");
    float invalid[Channels]{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()};unity.Process(invalid,1);
    Require(invalid[0]==0&&invalid[1]==0,"limiter sanitizes invalid samples");
    std::vector<float> releaseBlock(96000*Channels,.01f);limiter.Process(releaseBlock.data(),96000);
    Require(limiter.gain==1.,"limiter returns fully to unity after overload");
    auto ringStorage=std::make_unique<AudioRing>();auto& ring=*ringStorage;float in[24];for(int i=0;i<24;i++)in[i]=float(i);float result[36]{};
    ring.Push(in,2,false);Require(ring.Pop(result,3)==2,"ring shortage reported");Require(result[23]==23&&result[24]==0,"ring zero fills shortage");
    for(int k=0;k<20000;k++){ring.Push(in,2,false);Require(ring.Pop(result,2)==2&&result[17]==17,"ring wrap integrity");}
    std::vector<float> backlog(6000*Channels);
    for(unsigned f=0;f<6000;f++)for(unsigned c=0;c<Channels;c++)backlog[f*Channels+c]=float(f);
    ring.Push(backlog.data(),6000,false);ring.Pop(result,1);
    Require(result[0]==0&&ring.Queued()==5999,"a scheduling backlog never silently deletes dialogue samples");
    std::cout<<"PASS: directional sphere sweep, diagonal focus, zenith continuity, energy/LFE, below-listener, linked limiter, ring wrap/underflow\n";
    if(argc>1&&std::string(argv[1])=="--objects"){
        auto output=std::make_unique<SpatialOutput>();
        output->mix.Load(true);
        std::cout<<"Configured object limit="<<output->mix.objectLimit<<" front="<<output->mix.front<<" rear="<<output->mix.rear<<"\n";
        output->mix.objectLimit=LaneCount;
        output->ring.width=CaptureWidth;
        if(!output->Start()){std::cerr<<"stream unavailable "<<std::hex<<output->status.load()<<"\n";return 2;}
        auto& bus=output->ring.bus;
        unsigned capacity=bus.capacity;
        std::vector<float> samples(480*CaptureWidth);
        for(unsigned i=0;i<LaneCount;i++){
            LaneState info;
            info.position={0,0,1};info.bed[0]=1;info.priority=1;
            bus.state[i].Publish(info);
        }
        for(unsigned k=0;k<150;k++){
            for(unsigned f=0;f<480;f++)for(unsigned i=0;i<LaneCount;i++)
                samples[f*CaptureWidth+Channels+i]=(k<60||k>=100)?(f%2?1e-10f:-1e-10f):0;
            output->ring.Push(samples.data(),480,false);
            Sleep(10);
        }
        output->Stop();
        std::cout<<"capacity="<<capacity<<" peak="<<bus.peakActive<<" fallback frames="<<bus.fallbackFrames<<" frames="<<output->frames<<" HRESULT="<<std::hex<<output->status.load()<<"\n";
        Require(output->frames>0&&output->status==S_OK,"stream ran");
        Require(!capacity||bus.peakActive>0,"object activation");
        Require(capacity>=LaneCount||bus.fallbackFrames>0,"overflow routed to bed");
    }
    if(argc>1&&std::string(argv[1])=="--stream"){
        auto storage=std::make_unique<SpatialOutput>();auto& output=*storage;if(!output.Start()){std::cout<<"Spatial start failed HRESULT="<<std::hex<<output.status.load()<<"\n";return 2;}
        std::array<float,480*Channels> zero{};
        for(int i=0;i<300;i++){output.ring.Push(zero.data(),480,false);Sleep(10);}
        output.Stop();std::cout<<"Spatial static 7.1.4 stream HRESULT="<<std::hex<<output.status.load()<<std::dec<<" rendered_frames="<<output.frames<<"\n";
        return output.frames>0&&output.status==S_OK?0:3;
    }
}
