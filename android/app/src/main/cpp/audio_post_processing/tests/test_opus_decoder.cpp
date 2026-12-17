#include "../opus_decoder.h"
#include <cmath>
#include <cstdio>
#include <vector>
int main(int argc,char** argv){if(argc<2)return 1;for(int i=1;i<argc;++i){voracle::audio::OpusDecoder d;if(!d.open(argv[i])||d.length()<=0)return 2;std::vector<float> b(4096);long long total=0;double sum=0;int n;while((n=d.read(b.data(),b.size()))>0){total+=n;for(int j=0;j<n;++j){if(!std::isfinite(b[j]))return 3;sum+=b[j]*b[j];}}if(n<0||total!=d.length()||!d.seek(0)||d.read(b.data(),128)!=128)return 4;printf("%s: %lld frames, %.3f s, RMS %.6f\n",argv[i],total,total/48000.,std::sqrt(sum/total));}return 0;}
