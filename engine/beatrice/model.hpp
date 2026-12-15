#pragma once
#include "attention.hpp"
#include "causal.hpp"
#include <fstream>
#include <iostream>
#include <chrono>
#include <numeric>
#if defined(__AVX2__) || defined(_M_AVX2)
#include <immintrin.h>
#endif
using V=std::vector<float>;
inline V read(std::istream& f,int n){V v(n);if(!f.read((char*)v.data(),n*4))throw std::runtime_error("weights");return v;}
inline float gelu(float x){return .5f*x*(1+std::tanh(.7978845608f*(x+.044715f*x*x*x)));}
struct Linear{int i,o;V w,b;Linear(std::istream& f,int i,int o):i(i),o(o),w(read(f,i*o)),b(read(f,o)){} V run(const V& x){V y(o);for(int j=0;j<o;j++){const float* a=w.data()+j*i;const float* v=x.data();float s=0;int k=0;
#if defined(__AVX2__) || defined(_M_AVX2)
__m256 u=_mm256_setzero_ps(),z=u;
for(;k+16<=i;k+=16){u=_mm256_fmadd_ps(_mm256_loadu_ps(a+k),_mm256_loadu_ps(v+k),u);z=_mm256_fmadd_ps(_mm256_loadu_ps(a+k+8),_mm256_loadu_ps(v+k+8),z);}
alignas(32) float sums[8];_mm256_store_ps(sums,_mm256_add_ps(u,z));for(float t:sums)s+=t;
#endif
for(;k<i;k++)s+=a[k]*v[k];y[j]=s+b[j];}return y;}};
struct Norm{V w,b;Norm(std::istream& f):w(read(f,128)),b(read(f,128)){} V run(const V& x){float m=std::accumulate(x.begin(),x.end(),0.f)/128,s=0;for(float v:x)s+=(v-m)*(v-m);s=1/std::sqrt(s/128+1e-5f);V y(128);for(int i=0;i<128;i++)y[i]=(x[i]-m)*s*w[i]+b[i];return y;}};
struct Conv{int i,o,k,stride;V w;Conv(std::istream& f,int i,int o,int k,int s):i(i),o(o),k(k),stride(s),w(read(f,i*o*k)){} V run(const V& x){int n=x.size()/i,t=(n-k)/stride+1;V y(o*t);for(int a=0;a<o;a++)for(int j=0;j<t;j++){float s=0;for(int c=0;c<i;c++)for(int z=0;z<k;z++)s+=w[(a*i+c)*k+z]*x[c*n+j*stride+z];y[a*t+j]=gelu(s);}return y;}};
inline beatrice::Causal causal(std::istream& f,int k,int g){auto w=read(f,128*(128/g)*k);auto b=read(f,128);return {128,128,k,1,g,0,std::move(w),std::move(b)};}
struct Block{Norm an;Linear qkv,out;beatrice::Attention att;beatrice::Causal dw;Norm norm;Linear p1,p2;V gamma;Block(std::istream& f):an(f),qkv(f,128,384),out(f,128,128),att(4,32,384),dw(causal(f,17,128)),norm(f),p1(f,128,384),p2(f,384,128),gamma(read(f,128)){} void run(V& x){auto q=qkv.run(an.run(x));V a(128);att.push(q.data(),q.data()+128,q.data()+256,a.data());a=out.run(a);for(int i=0;i<128;i++)x[i]+=a[i];dw.push(x.data(),a.data());a=p1.run(norm.run(a));for(auto& v:a)v=gelu(v);a=p2.run(a);for(int i=0;i<128;i++)x[i]+=a[i]*gamma[i];}};
#include "pocketfft_hdronly.h"
#include <complex>
#include <random>
struct VN{V w,b;bool identity;VN(std::istream& f,bool id):w(read(f,256)),b(read(f,256)),identity(id){} V run(const V& x){if(identity)return x;float m=std::accumulate(x.begin(),x.end(),0.f)/256,s=0;for(float v:x)s+=(v-m)*(v-m);s=1/std::sqrt(s/256+1e-5f);V y(256);for(int i=0;i<256;i++)y[i]=(x[i]-m)*s*w[i]+b[i];return y;}};
inline float silu(float x){return x/(1+expf(-x));}
inline beatrice::Causal vc(std::istream& f,int k,int g,int d){auto w=read(f,256*(256/g)*k);auto b=read(f,256);return {256,256,k,1,g,d,std::move(w),std::move(b)};}
struct Cross{VN n;Linear q,o;V kv;Cross(std::istream& f):n(f,false),q(f,256,128),o(f,128,256),kv(read(f,384*256)){} V run(const V& x){auto a=q.run(n.run(x));V y(128),s(384);for(int h=0;h<4;h++){float mx=-INFINITY;for(int t=0;t<384;t++){float z=0;for(int j=0;j<32;j++)z+=a[h*32+j]*kv[t*256+h*32+j];s[t]=z/std::sqrt(32.f);mx=std::max(mx,s[t]);}float sum=0;for(auto& z:s){z=expf(z-mx);sum+=z;}for(int t=0;t<384;t++)for(int j=0;j<32;j++)y[h*32+j]+=s[t]/sum*kv[t*256+128+h*32+j];}return o.run(y);}};
#include <memory>
struct VB{std::unique_ptr<Cross> cross;beatrice::Causal dw;VN norm;Linear p1,p2;V gamma,sc;VB(std::istream& f,bool c,bool ws):cross(c?new Cross(f):nullptr),dw(vc(f,33,256,0)),norm(f,ws),p1(f,256,512),p2(f,512,256),gamma(read(f,256)),sc(read(f,2)){} void run(V& x){if(cross){auto a=cross->run(x);for(int i=0;i<256;i++)x[i]+=a[i];}V a=x,y(256);for(auto& v:a)v*=sc[0];dw.push(a.data(),y.data());a=p1.run(norm.run(y));for(auto& v:a)v=gelu(v);a=p2.run(a);for(int i=0;i<256;i++)x[i]+=a[i]*gamma[i]*sc[1];}};
struct Stack{beatrice::Causal embed;VN n;std::vector<VB> blocks;std::unique_ptr<VN> fin;Stack(std::istream& f,int count,bool cross):embed(vc(f,cross?7:3,1,cross?2:0)),n(f,!cross){for(int i=0;i<count;i++)blocks.emplace_back(f,cross,!cross);fin.reset(new VN(f,!cross));}bool run(const V& x,V& y){y.resize(256);if(!embed.push(x.data(),y.data()))return false;y=n.run(y);for(auto& b:blocks)b.run(y);y=fin->run(y);return true;}};
struct Voc{Linear phone,pfeat;V pitch,speaker;Stack pre,ir;Linear ih;Stack ap;Linear ah;Stack post;Linear ph;V window,scale;Voc(std::istream& f):phone(f,128,256),pfeat(f,4,256),pitch(read(f,448*256)),speaker(read(f,256)),pre(f,4,true),ir(f,2,false),ih(f,256,512),ap(f,1,false),ah(f,256,240),post(f,1,false),ph(f,256,512),window(read(f,512)),scale(read(f,3)){} V condition(V p,int bin,const V& features){float s=0;for(float a:p)s+=a*a;s=1/std::sqrt(s/128+1.1920929e-7f);for(auto& a:p)a*=s;auto x=phone.run(p),y=pfeat.run(features);for(int i=0;i<256;i++)x[i]=silu(x[i]+y[i]+pitch[bin*256+i]+speaker[i]);return x;}bool run(const V& x,V& a,V& b,V& c){V z;if(!pre.run(x,z))return false;auto gen=[&](Stack& s,Linear& l,float scale){V y;s.run(z,y);for(auto& v:y)v=silu(v);y=l.run(y);for(auto& v:y)v*=scale;return y;};a=gen(ir,ih,scale[0]);b=gen(ap,ah,scale[1]);c=gen(post,ph,scale[2]);return true;}};
struct FFT{int n;V time;std::vector<std::complex<float>> freq;
FFT(int n):n(n),time(n),freq(n/2+1){}
void forward(const V& x){std::fill(time.begin(),time.end(),0);std::copy(x.begin(),x.end(),time.begin());pocketfft::r2c<float>({size_t(n)},{sizeof(float)},{sizeof(std::complex<float>)},size_t(0),true,time.data(),freq.data(),1.f,1);}
void inverse(){pocketfft::c2r<float>({size_t(n)},{sizeof(std::complex<float>)},{sizeof(float)},size_t(0),false,freq.data(),time.data(),1.f/n,1);}
};
struct Synth{FFT ir{512},noisefft{480},filter{768};V periodic=V(752),ap=V(480),post=V(768),noise=V(240),window;double phase=.25;std::mt19937 rng{42};std::uniform_real_distribution<float> rand{-.5f,.5f};Synth(V w):window(std::move(w)){for(auto& a:noise)a=rand(rng);}V run(const V& a,const V& b,V c,float f0,float next){for(int j=0;j<240;j++){double inc=(j==239?next:f0)/24000.,p=phase+inc;if(p>=1){float frac=(1-phase)/inc;for(int k=0;k<=256;k++){float ang=(k==0||k==256?0:a[256+k])+(k%2?3.14159265359f:0)-6.28318530718f*k*frac/512;ir.freq[k]=std::polar(expf(a[k]),ang);}ir.inverse();for(int k=0;k<512;k++)periodic[j+k]+=ir.time[k]*window[k];}phase=p-floor(p);}V exc=noise;for(auto& v:noise)v=rand(rng);exc.insert(exc.end(),noise.begin(),noise.end());noisefft.forward(exc);noisefft.freq[0]=0;for(int k=1;k<=240;k++)noisefft.freq[k]*=b[k-1];noisefft.inverse();for(int k=0;k<480;k++)ap[k]+=noisefft.time[k]*(.5f-.5f*cosf(6.28318530718f*k/480));c[0]+=1;filter.forward(c);auto h=filter.freq;V x(240);for(int k=0;k<240;k++)x[k]=periodic[k]+ap[k];filter.forward(x);for(int k=0;k<=384;k++)filter.freq[k]*=h[k];filter.inverse();for(int k=0;k<768;k++)post[k]+=filter.time[k];V y(post.begin(),post.begin()+240);for(auto* v:{&periodic,&ap,&post}){std::move(v->begin()+240,v->end(),v->begin());std::fill(v->end()-240,v->end(),0);}return y;}};
struct N{int n;V w,b;N(std::istream& f,int n):n(n),w(read(f,n)),b(read(f,n)){} V run(const V& x){float m=std::accumulate(x.begin(),x.end(),0.f)/n,s=0;for(float v:x)s+=(v-m)*(v-m);s=1/std::sqrt(s/n+1e-5f);V y(n);for(int i=0;i<n;i++)y[i]=(x[i]-m)*s*w[i]+b[i];return y;}};
inline beatrice::Causal pc(std::istream& f,int k,int g,int d){auto w=read(f,192*(192/g)*k);auto b=read(f,192);return {192,192,k,1,g,d,std::move(w),std::move(b)};}
struct PB{beatrice::Causal dw;N norm;Linear p1,p2;V gamma,scale,sc;PB(std::istream& f):dw(pc(f,33,192,0)),norm(f,192),p1(f,192,384),p2(f,384,192),gamma(read(f,192)),scale(read(f,1)),sc(read(f,2)){} void run(V& x){V a=x,y(192);for(auto& v:a)v*=sc[0];dw.push(a.data(),y.data());a=p1.run(norm.run(y));for(auto& v:a)v=gelu(v);a=p2.run(a);for(int i=0;i<192;i++)x[i]+=a[i]*gamma[i]*scale[0]*sc[1];}};

struct PitchEngine{
 Linear a0,a1,b0,b1;beatrice::Causal emb;N en;std::vector<PB> blocks;N fin;Linear head;V cs,sn,pr,pi;
 static std::vector<PB> load(std::istream& f){std::vector<PB> b;for(int i=0;i<9;i++)b.emplace_back(f);return b;}
 PitchEngine(std::istream& f):a0(f,192,192),a1(f,192,192),b0(f,256,192),b1(f,192,192),emb(pc(f,3,1,1)),en(f,192),blocks(load(f)),fin(f,192),head(f,192,448),cs(64*560),sn(cs.size()),pr(64),pi(64){for(int k=0;k<64;k++)for(int j=0;j<560;j++){double p=6.283185307179586*k*j/560;cs[k*560+j]=cos(p);sn[k*560+j]=-sin(p);} }
 bool run(const float* w,V& logits){V x(192),y(192);if(w){V a(192),b(256);for(int k=0;k<64;k++){float r=0,i=0;for(int j=0;j<560;j++){r+=w[j]*cs[k*560+j];i+=w[j]*sn[k*560+j];}a[k]=log10f(sqrtf(r*r+i*i)+1e-5f);float dr=r*pr[k]+i*pi[k],di=i*pr[k]-r*pi[k],d=sqrtf(dr*dr+di*di)+1e-5f;a[k+64]=dr/d;a[k+128]=di/d;pr[k]=r;pi[k]=i;}for(int k=0;k<256;k++){float s=0;for(int j=0;j<304;j++){float d=w[256+j]-w[255-k+j];s+=d*d;}b[k]=sqrtf(s*2/304);}a=a0.run(a);b=b0.run(b);for(auto& v:a)v=gelu(v);for(auto& v:b)v=gelu(v);a=a1.run(a);b=b1.run(b);for(int j=0;j<192;j++)x[j]=gelu(a[j]+b[j]);}if(!emb.push(x.data(),y.data()))return false;x=en.run(y);for(auto& b:blocks)b.run(x);y=head.run(fin.run(x)); logits=y;return true; }
};

struct PhoneEngine{std::vector<Conv> cs;Norm proj;beatrice::Causal embed;Norm en;std::vector<Block> blocks;Norm fin;Linear head;
 static std::vector<Conv> convs(std::istream& f){std::vector<Conv> cs;int ch[]={1,16,32,64,128,128,128},ks[]={10,3,3,3,3,2},ss[]={5,2,2,2,2,2};for(int i=0;i<6;i++)cs.emplace_back(f,ch[i],ch[i+1],ks[i],ss[i]);return cs;}
 static std::vector<Block> bs(std::istream& f){std::vector<Block> b;for(int i=0;i<20;i++)b.emplace_back(f);return b;}
 PhoneEngine(std::istream& f):cs(convs(f)),proj(f),embed(causal(f,9,1)),en(f),blocks(bs(f)),fin(f),head(f,128,128){}
 V run(V x){for(auto& c:cs)x=c.run(x);x=proj.run(x);V a(128);embed.push(x.data(),a.data());x=en.run(a);for(auto& b:blocks)b.run(x);x=fin.run(x);for(auto& v:x)v=gelu(v);return head.run(x);}
};

#include <thread>
struct PF{int bin;V feat;};
inline PF sample(V y){float mx=*std::max_element(y.begin(),y.end()),sum=0;for(auto& a:y){a=expf(a-mx);sum+=a;}for(auto& a:y)a/=sum;float uv=y[0];y[0]=-100;V band(445);for(int i=0;i<445;i++)band[i]=y[i]+y[i+1]+y[i+2]+y[i+3];int b=std::max_element(band.begin(),band.end())-band.begin();int bin=std::max_element(y.begin()+b,y.begin()+b+4)-y.begin();return {bin,{uv,b>96?band[b-96]/(band[b]+1e-6f):0,b<=348?band[b+96]/(band[b]+1e-6f):0}};}
