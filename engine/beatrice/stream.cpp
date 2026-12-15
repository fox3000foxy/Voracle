#include "stream.hpp"
#include "model.hpp"
#include <deque>
#include <thread>
#include <condition_variable>
#include <mutex>
#include <exception>
#include <filesystem>
#include <sstream>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace beatrice {
struct Stream::Impl {
    std::ifstream pf,tf;
    std::istringstream vf;
    PhoneEngine phone;
    PitchEngine pitch;
    Voc voc;
    Synth synth;
    std::deque<float> audio=std::deque<float>(200,0);
    std::deque<V> phones;
    std::deque<PF> pitches;
    std::deque<float> energies;
    size_t base=0,pi=0,ei=0,ci=0,ab=0,si=0;
    V pa,pb,pc;
    float last=0;
    size_t trim=120;
    static std::ifstream open(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("Missing Beatrice weights");return f;}
    static std::string voiceData(const std::filesystem::path& p,int speaker){
#ifdef _WIN32
        if(speaker<0){
            HMODULE h=LoadLibraryExW(p.c_str(),nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
            if(!h)throw std::runtime_error("Cannot open voice DLL");
            auto r=FindResourceW(h,MAKEINTRESOURCEW(101),MAKEINTRESOURCEW(10));
            auto data=r?LoadResource(h,r):nullptr;auto ptr=data?LockResource(data):nullptr;
            if(!ptr){FreeLibrary(h);throw std::runtime_error("Missing voice resource");}
            std::string result(static_cast<const char*>(ptr),SizeofResource(h,r));FreeLibrary(h);return result;
        }
#endif
        auto f=open(p/("vocoder-"+std::to_string(speaker)+".weights"));return {std::istreambuf_iterator<char>(f),{}};
    }
public:
    Profile profile;
    explicit Impl(const std::filesystem::path& p,int speaker):pf(open((speaker<0?p.parent_path().parent_path()/"engine":p)/"phone.weights")),tf(open((speaker<0?p.parent_path().parent_path()/"engine":p)/"pitch.weights")),vf(voiceData(p,speaker),std::ios::binary),phone(pf),pitch(tf),voc(vf),synth(voc.window){worker=std::thread([this]{loop();});}
    void reset(){
        phone.embed.reset();for(auto& b:phone.blocks){b.att.reset();b.dw.reset();}
        pitch.emb.reset();for(auto& b:pitch.blocks)b.dw.reset();
        std::fill(pitch.pr.begin(),pitch.pr.end(),0);std::fill(pitch.pi.begin(),pitch.pi.end(),0);
        for(auto* stack:{&voc.pre,&voc.ir,&voc.ap,&voc.post}){stack->embed.reset();for(auto& b:stack->blocks)b.dw.reset();}
        synth=Synth(voc.window);
        audio.assign(200,0);phones.clear();pitches.clear();energies.clear();
        base=pi=ei=ci=ab=si=0;pa.clear();pb.clear();pc.clear();last=0;trim=120;profile={};
    }
    std::mutex workerMutex;
    std::condition_variable workerCv;
    bool pending=false,done=true,stop=false;
    std::exception_ptr error;
    double pitchTime=0;
    std::thread worker;
    void pitchWork(){
        auto t=std::chrono::steady_clock::now();
        while(ei*160+560<=ab+audio.size()){
            auto i=ei++*160-ab;V w(audio.begin()+i,audio.begin()+i+560);
            float e=0;for(int j=0;j<560;j++){float c=cosf(3.14159265359f*(j-279.5f)/560);e+=w[j]*w[j]*c*c;}
            energies.push_back(.5f*log10f(std::max(e,1e-3f)));
            V logits;if(pitch.run(w.data(),logits))pitches.push_back(sample(logits));
        }
        pitchTime=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
    }
    void loop(){
        std::unique_lock<std::mutex> lock(workerMutex);
        for(;;){
            workerCv.wait(lock,[&]{return pending||stop;});
            if(stop)return;
            pending=false;lock.unlock();
            try{pitchWork();}catch(...){error=std::current_exception();}
            lock.lock();done=true;workerCv.notify_all();
        }
    }
    ~Impl(){{std::lock_guard<std::mutex> lock(workerMutex);stop=true;}workerCv.notify_all();if(worker.joinable())worker.join();}
    V push(const float* x,int semitones){
        audio.insert(audio.end(),x,x+160);
        V out;
        using Clock=std::chrono::steady_clock;
        auto t=Clock::now();
        auto ms=[&]{auto now=Clock::now();double d=std::chrono::duration<double,std::milli>(now-t).count();t=now;return d;};
        ++profile.frames;
        {std::lock_guard<std::mutex> lock(workerMutex);done=false;pending=true;error=nullptr;}
        workerCv.notify_one();
        while(pi*160+400<=ab+audio.size()){
            auto i=pi++*160+160-ab;
            phones.push_back(phone.run(V(audio.begin()+i,audio.begin()+i+240)));
        }
        profile.phone+=ms();
        {std::unique_lock<std::mutex> lock(workerMutex);workerCv.wait(lock,[&]{return done;});}
        if(error)std::rethrow_exception(error);
        profile.pitch+=pitchTime;
        ms();
        auto reflect=[](size_t i,size_t d){return i>=d?i-d:d-i;};
        while(ci<pi && reflect(ci,2)<base+pitches.size() && reflect(ci,1)<base+energies.size()){
            auto i=ci++;auto p=pitches.at(reflect(i,2)-base);
            V feat={energies.at(reflect(i,1)-base),p.feat[0],p.feat[1],p.feat[2]};
            V a,b,c;
            bool ready=voc.run(voc.condition(phones.front(),std::clamp(p.bin+8*semitones,1,447),feat),a,b,c);
            profile.vocoder+=ms();
            if(ready){
                float f=55*exp2f(std::clamp(pitches.at(i-2-base).bin+8*semitones,1,447)/96.f);
                if(!pa.empty()){
                    auto y=synth.run(pa,pb,pc,last,f);
                    for(float v:y){if(!std::isfinite(v))throw std::runtime_error("Nonfinite Beatrice output");if(trim)--trim;else out.push_back(v);}
                    ++si;
                    profile.synth+=ms();
                }
                pa=std::move(a);pb=std::move(b);pc=std::move(c);last=f;
            }
            phones.pop_front();
            profile.vocoder+=ms();
        }
        while(base+2<ci){pitches.pop_front();energies.pop_front();++base;}
        auto keep=std::min(pi*160+160,ei*160);
        while(ab<keep){audio.pop_front();++ab;}
        return out;
    }
};
Stream::Stream(const std::filesystem::path& p,int speaker):impl(std::make_unique<Impl>(p,speaker)){}
Stream::~Stream()=default;
void Stream::reset(){impl->reset();profile={};}
std::vector<float> Stream::push(const float* x,int semitones){
    impl->profile=profile;
    auto y=impl->push(x,semitones);
    profile=impl->profile;
    return y;
}
}
