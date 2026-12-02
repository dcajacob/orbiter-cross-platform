// Licensed under the MIT License
#include "FlightEffects.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <random>

namespace orbiter::production {
namespace {
using Spec = PARTICLESTREAMSPEC;
double unit(double x) { return std::clamp(x,0.0,1.0); }
double fraction(double x, double low, double high) {
    return high > low ? unit((x-low)/(high-low)) : double(x >= high);
}
double opacity(const Spec& s, double level, double atmosphere) {
    double l = level, a = 0;
    switch (s.levelmap) {
    case Spec::LVL_FLAT: l=s.lmin; break;
    case Spec::LVL_LIN: break;
    case Spec::LVL_SQRT: l=std::sqrt(unit(l)); break;
    case Spec::LVL_PLIN: l=fraction(l,s.lmin,s.lmax); break;
    case Spec::LVL_PSQRT: l=std::sqrt(fraction(l,s.lmin,s.lmax)); break;
    }
    switch (s.atmsmap) {
    case Spec::ATM_FLAT: a=s.amin; break;
    case Spec::ATM_PLIN: a=fraction(atmosphere,s.amin,s.amax); break;
    case Spec::ATM_PLOG:
        if (atmosphere>0 && s.amin>0 && s.amax>s.amin)
            a=unit(std::log(atmosphere/s.amin)/std::log(s.amax/s.amin));
        break;
    }
    return unit(l*a);
}
VECTOR3 normal(VECTOR3 v, VECTOR3 fallback) {
    const double n=length(v);
    return n>1e-9 ? v/n : fallback;
}
struct Sprite {
    VECTOR3 centre, horizontal, vertical;
    double u0,v0,u1,v1;
    SURFHANDLE texture;
    float alpha, brightness, blue;
    bool additive, mirror = false, beacon = false;
};
void append(EffectFrame& frame,const Sprite& s) {
    if (s.centre.z+length(s.horizontal)+length(s.vertical)<0.1 || !s.texture || (!s.beacon && s.alpha<=0)) return;
    const unsigned first=unsigned(frame.vertices.size());
    const float paintX=s.beacon ? -std::max(1e-4f, s.alpha) : s.alpha;
    const auto vertex=[&](double x,double y,double u,double v) {
        const auto p=s.centre+s.horizontal*x+s.vertical*y;
        frame.vertices.push_back({{float(p.x),float(p.y),float(p.z)},
            {paintX,s.brightness,s.blue},{float(u),float(v)}});
    };
    const auto left=s.mirror?s.u1:s.u0, right=s.mirror?s.u0:s.u1;
    vertex(-1,1,left,s.v0); vertex(1,1,right,s.v0); vertex(-1,-1,left,s.v1);
    vertex(-1,-1,left,s.v1); vertex(1,1,right,s.v0); vertex(1,-1,right,s.v1);
    if (!frame.batches.empty() && frame.batches.back().texture==s.texture && frame.batches.back().additive==s.additive)
        frame.batches.back().count+=6;
    else frame.batches.push_back({s.texture,first,6,s.additive});
}
}

class FlightEffects::Stream final : public oapi::ParticleStream {
public:
    struct Puff { VECTOR3 world, velocity; double age, lifetime, alpha; unsigned tile; };
    Stream(NativeGraphics* client,const Spec& spec,OBJHANDLE entry,unsigned seed)
        : ParticleStream(client,nullptr), spec(spec), reentry(entry!=nullptr), rng(seed) {
        if (entry) Attach(entry,_V(0,0,0),_V(0,0,0),&entryLevel);
    }
    bool expired() const { return !hRef && puffs.empty(); }
    void Advance(double dt) {
        auto* vessel=hRef ? oapiGetVesselInterface(hRef) : nullptr;
        const double rho=vessel ? std::max(0.0,vessel->GetAtmDensity()) : density;
        if (vessel) {
            VECTOR3 air{};
            vessel->GetGlobalVel(sourceVelocity);
            vessel->GetAirspeedVector(FRAME_GLOBAL,air);
            ambientVelocity=sourceVelocity-air;
            density=rho;
        }
        const double drag=std::max(0.0,spec.atmslowdown)*(reentry ? 1.0 : std::sqrt(rho)/1.1371);
        const double decay=std::exp(-std::max(0.0,drag)*dt);
        const double travel=drag>1e-8 ? (1-decay)/drag : dt;
        for (auto& p:puffs) {
            p.age+=dt;
            const auto relative=p.velocity-ambientVelocity;
            p.world+=ambientVelocity*dt+relative*travel;
            p.velocity=ambientVelocity+relative*decay;
        }
        puffs.erase(std::remove_if(puffs.begin(),puffs.end(),[](const Puff& p){return p.age>=p.lifetime;}),puffs.end());
        if (!vessel || !level || !(*level>0) || spec.srcrate<=0 || spec.lifetime<=0) { remainder=0; return; }
        const double speed=vessel->GetAirspeed();
        const double atmosphere=reentry ? .5*std::pow(rho,.6)*speed*speed*speed : rho;
        const double alpha=opacity(spec,*level,atmosphere);
        if (alpha<=.01) { remainder=0; return; }
        VECTOR3 origin; vessel->Local2Global(*pos,origin);
        MATRIX3 rotation; vessel->GetRotationMatrix(rotation);
        const VECTOR3 jet=mul(rotation,*dir)*(-spec.v0);
        // Match the stock OpenGL spacing: speed-dependent jets use a 15 ms
        // minimum interval before the fivefold exhaust density multiplier.
        const double rateAtSpeed=spec.srcrate*(1+.1*speed/std::max(.1,spec.srcsize));
        const double rate=(reentry || spec.v0>10 ? std::min(1/.015,rateAtSpeed) : spec.srcrate)
            *(reentry ? 1 : 5);
        // A time jump ages the old trail out. Only emit particles that can still be alive.
        const double span=std::min(dt,4*spec.lifetime);
        const double credit=remainder+span*rate;
        const unsigned count=unsigned(std::min(credit,3000.0));
        remainder=std::fmod(credit,1.0);
        for (unsigned i=0;i<count && puffs.size()<3000;++i) {
            const double age=(double(i)+remainder)/rate;
            const double life=std::min(4.0*spec.lifetime,-spec.lifetime*std::log(std::max(1e-6,1.0-random())));
            if (age>=life) continue;
            const auto noise=[&]{return random()-.5;};
            const VECTOR3 spread=_V(noise(),noise(),noise())*(spec.srcspread*(reentry ? speed : spec.v0));
            VECTOR3 birth=origin;
            if (reentry) birth+=_V(noise(),noise(),noise())*vessel->GetSize();
            const auto relative=jet+spread;
            const auto launch=sourceVelocity+relative;
            const double lost=drag>1e-8 ? -std::expm1(-drag*age)/drag : age;
            puffs.push_back({birth+(ambientVelocity-sourceVelocity)*age+(launch-ambientVelocity)*lost,
                ambientVelocity+(launch-ambientVelocity)*std::exp(-std::max(0.0,drag)*age),
                age,life,alpha,unsigned(rng()&7)});
        }
    }
    void Sprites(std::vector<Sprite>& sprites,const VECTOR3& eye,const MATRIX3& camera,SURFHANDLE fallback,EffectFrame& frame) const {
        const bool diffuse=spec.ltype==Spec::DIFFUSE;
        for (const auto& p:puffs) {
            const double size=std::max(.001,spec.srcsize+p.age*spec.growthrate);
            const auto c=tmul(camera,p.world-eye);
            if (c.z+size<=.1) continue;
            const double u=(p.tile&1)*.5, v=((p.tile>>1)&1)*.5;
            const float alpha=float(std::max(0.1,p.alpha*(1.0-p.age*(0.5/spec.lifetime))));
            sprites.push_back({c,_V(size,0,0),_V(0,size,0),u,v,u+.5,v+.5,
                spec.tex?spec.tex:fallback,alpha,1.f,reentry?.6f:1.f,!diffuse,bool(p.tile&4)});
            if (reentry) ++frame.reentry; else if (diffuse) ++frame.smoke; else ++frame.glow;
        }
    }
private:
    double random() { return std::generate_canonical<double,24>(rng); }
    Spec spec;
    bool reentry;
    std::minstd_rand rng;
    double entryLevel=1, remainder=0, density=0;
    VECTOR3 ambientVelocity{}, sourceVelocity{};
    std::vector<Puff> puffs;
};
FlightEffects::FlightEffects()=default;
FlightEffects::~FlightEffects()=default;
oapi::ParticleStream* FlightEffects::Create(NativeGraphics* client,Spec* spec,OBJHANDLE reentry) {
    static const Spec defaults{0,8,.5,100,.3,8,.5,3,Spec::DIFFUSE,Spec::LVL_SQRT,0,1,Spec::ATM_PLOG,1e-4,1};
    streams_.push_back(std::make_unique<Stream>(client,spec ? *spec : defaults,reentry,seed_++));
    return streams_.back().get();
}
void FlightEffects::Clear() { streams_.clear(); frame_={}; previous_=-1; seed_=1; }
void FlightEffects::Advance() {
    const double now=oapiGetSimTime();
    const double dt=previous_>=0 ? now-previous_ : 0;
    previous_=now;
    if (dt<=0) return;
    for (auto& s:streams_) s->Advance(dt);
    streams_.erase(std::remove_if(streams_.begin(),streams_.end(),
        [](const auto& s){return s->expired();}),streams_.end());
}
EffectFrame& FlightEffects::Build(SURFHANDLE exhaust,SURFHANDLE contrail) {
    frame_.vertices.clear(); frame_.batches.clear();
    frame_.flames=frame_.smoke=frame_.glow=frame_.reentry=0;
    MATRIX3 camera; VECTOR3 eye;
    oapiCameraRotationMatrix(&camera); oapiCameraGlobalPos(&eye);
    std::vector<Sprite> sprites;
    for (const auto& s:streams_) s->Sprites(sprites,eye,camera,contrail,frame_);
    const double simt=oapiGetSimTime();
    for (unsigned n=0;n<oapiGetVesselCount();++n) {
        auto* ship=oapiGetVesselInterface(oapiGetVesselByIndex(n));
        for (unsigned i=0;i<ship->GetExhaustCount();++i) {
            const double level=ship->GetExhaustLevel(i);
            EXHAUSTSPEC e{};
            if (!(level>0) || !ship->GetExhaustSpec(i,&e) || !e.ldir || !e.lpos) continue;
            MATRIX3 rotation; ship->GetRotationMatrix(rotation);
            const VECTOR3 axis=normal(tmul(camera,mul(rotation,-*e.ldir)),_V(0,0,-1));
            VECTOR3 origin; ship->Local2Global(*e.lpos,origin);
            const VECTOR3 nozzle=tmul(camera,origin-eye)+axis*e.lofs;
            if (nozzle.z+e.lsize+7*e.wsize<=.1) continue;
            const auto sight=normal(nozzle,_V(0,0,1));
            const auto side=normal(crossp(sight,axis),normal(crossp(_V(0,1,0),axis),_V(1,0,0)));
            const auto up=normal(crossp(sight,side),_V(0,1,0));
            const auto texture=e.tex?e.tex:exhaust;
            const float alpha=float(unit(level)*(1-unit(e.modulate)*(.5+.5*std::sin(simt*73+i))));
            sprites.push_back({nozzle+axis*(e.lsize*.5),side*e.wsize,axis*(-.5*e.lsize),
                .01,0,.24,1,texture,alpha,1,1,false});
            sprites.push_back({nozzle,side*(7*e.wsize),up*(7*e.wsize),
                .50390625,.00390625,.99609375,.49609375,texture,alpha,1,1,false});
            ++frame_.flames;
        }
        for (oapi::UInt32 idx=0; const BEACONLIGHTSPEC* bls=ship->GetBeacon(idx); ++idx) {
            if (!bls->active || !bls->pos || !bls->col) continue;
            if (bls->period>0.0) {
                double phase=std::fmod(simt+bls->tofs, bls->period);
                if (phase<0.0) phase+=bls->period;
                if (phase>bls->duration) continue;
            }
            VECTOR3 worldPos;
            ship->Local2Global(*bls->pos, worldPos);
            const VECTOR3 c=tmul(camera, worldPos-eye);
            if (c.z<=0.1) continue;
            const double cdist=length(c);
            double size=bls->size;
            if (cdist>50.0) size*=std::pow(cdist/50.0, bls->falloff);
            sprites.push_back({c, _V(size,0,0), _V(0,size,0),
                .50390625,.00390625,.99609375,.49609375,exhaust,
                float(std::clamp(bls->col->x,0.0,1.0)),
                float(std::clamp(bls->col->y,0.0,1.0)),
                float(std::clamp(bls->col->z,0.0,1.0)),
                true, false, true});
        }
    }
    std::stable_sort(sprites.begin(),sprites.end(),[](const Sprite& a,const Sprite& b){return a.centre.z>b.centre.z;});
    for (const auto& s:sprites) append(frame_,s);
    return frame_;
}
}
