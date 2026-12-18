#include "opus_decoder.h"
#include <opusfile.h>
#include <algorithm>
namespace voracle::audio {
OpusDecoder::~OpusDecoder(){close();}
bool OpusDecoder::open(const char* path) noexcept {close(); if(!path)return false; int error=0; file_=op_open_file(path,&error); return file_!=nullptr;}
void OpusDecoder::close() noexcept {if(file_)op_free(file_);file_=nullptr;}
int OpusDecoder::read(float* mono,int frames) noexcept {
 if(!file_||!mono||frames<=0)return OP_EINVAL;
 float stereo[2048]; int done=0;
 while(done<frames){int n=op_read_float_stereo(file_,stereo,2*std::min(1024,frames-done)); if(n<=0)return done?done:n; for(int i=0;i<n;++i)mono[done+i]=0.5f*(stereo[2*i]+stereo[2*i+1]);done+=n;}return done;
}
bool OpusDecoder::seek(std::int64_t frame) noexcept{return file_&&frame>=0&&op_pcm_seek(file_,frame)==0;}
std::int64_t OpusDecoder::length() const noexcept{return file_?op_pcm_total(file_,-1):-1;}
}
