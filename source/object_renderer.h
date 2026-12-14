#pragma once
// Lives entirely on the Windows render thread. Extra channels are isolated
// mono voices, never copies of the full game mix.
struct ObjectRenderer {
    struct Slot {
        Microsoft::WRL::ComPtr<ISpatialAudioObject> object;
        LaneState state;
        float blend=0,score=0;
        unsigned quiet=0;
    };
    std::array<Slot,LaneCount> slots;
    std::array<unsigned,LaneCount> order{};
    std::array<float*,LaneCount> buffers{};

    void Mix(ObjectBus& bus,ISpatialAudioObjectRenderStream* stream,UINT32 freeCount,
             uint64_t offset,unsigned got,unsigned n,float* block) noexcept {
        buffers.fill(nullptr);
        unsigned count=0;
        for(unsigned i=0;i<LaneCount;i++){
            auto& slot=slots[i];
            bus.state[i].Read(slot.state);
            float peak=0;
            for(unsigned f=0;f<got;f++)
                peak=std::max(peak,std::abs(bus.pcm[((offset+f)%AudioRing::Capacity)*LaneCount+i]));
            slot.quiet=peak>0.f?0:std::min(48000u,slot.quiet+n);
            slot.score=peak*slot.state.priority*(slot.object?1.3f:1.f);
            if(slot.score>0||slot.object)order[count++]=i;
        }
        std::sort(order.begin(),order.begin()+count,[&](unsigned a,unsigned b){return slots[a].score>slots[b].score;});
        unsigned active=0;
        // Hold objects briefly across gaps. A new louder voice can reclaim
        // a slot after a 10 ms fade, even on a saturated endpoint.
        for(unsigned j=0;j<count;j++){
            unsigned i=order[j];
            auto& slot=slots[i];
            bool wanted=j<bus.capacity.load()&&slot.quiet<5760&&slot.state.priority>0;
            if(!slot.object&&wanted&&freeCount&&slot.score>0&&
                SUCCEEDED(stream->ActivateSpatialAudioObject(AudioObjectType_Dynamic,&slot.object)))--freeCount;
            BYTE* data=nullptr;UINT32 size=0;
            auto& p=slot.state.position;
            if(slot.object){
                // X3DAudio uses positive forward. Windows Spatial Sound uses negative forward.
                if(FAILED(slot.object->SetPosition(p.x,p.y,-p.z))||
                   FAILED(slot.object->GetBuffer(&data,&size))||!data||size<n*sizeof(float)){
                    slot.object->SetEndOfStream(0);slot.object.Reset();
                }
            }
            if(!slot.object){slot.blend=0;if(slot.score>0)bus.fallbackFrames+=got;}
            else {buffers[i]=reinterpret_cast<float*>(data);++active;}
            float step=(slot.object&&wanted?1.f:-1.f)/480.f;
            for(unsigned f=0;f<n;f++){
                float sample=f<got?bus.pcm[((offset+f)%AudioRing::Capacity)*LaneCount+i]:0;
                if(!std::isfinite(sample))sample=0;
                slot.blend=std::clamp(slot.blend+step,0.f,1.f);
                if(buffers[i])buffers[i][f]=sample*slot.blend;
                if(slot.blend<1){
                    float rest=sample*(1-slot.blend);
                    for(unsigned c=0;c<Channels;c++)block[f*Channels+c]+=rest*slot.state.bed[c];
                }
            }
            if(slot.object&&!wanted&&slot.blend==0){
                slot.object->SetEndOfStream(n);slot.object.Reset();
                // GetBuffer memory is valid only while the object is active.
                buffers[i]=nullptr;--active;
            }
        }
        bus.active=active;
        if(active>bus.peakActive)bus.peakActive=active;
    }
};
