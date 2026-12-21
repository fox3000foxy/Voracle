#include "stream.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <fstream>
#include <string>
#include <filesystem>
static long rss(){
#ifdef __linux__
 std::ifstream f("/proc/self/status");std::string key,line;
 while(f>>key){if(key=="VmRSS:"){long n;f>>n;return n;}std::getline(f,line);}
#endif
 return -1;
}
static long descriptors(){
#ifdef __linux__
 return std::distance(std::filesystem::directory_iterator("/proc/self/fd"),std::filesystem::directory_iterator{});
#else
 return -1;
#endif
}
int main(int argc,char**argv){
 if(argc!=3)return 1;
 const auto fd=descriptors();
 std::array<float,160> x{};
 for(int cycle=0;cycle<std::stoi(argv[2]);++cycle){
  {
   beatrice::Stream s(argv[1],0);
   for(int pass=0;pass<2;++pass){
    size_t count=0;
    for(int frame=0;frame<100;++frame){
     for(size_t j=0;j<x.size();++j)x[j]=.05f*std::sin((frame*160+j)*.0863938);
     auto y=s.push(x.data());count+=y.size();
     for(float v:y)if(!std::isfinite(v))return 2;
    }
    if(!count)return 3;
    s.reset();
   }
  }
  std::cout<<"cycle="<<cycle<<" rss_kib="<<rss()<<" fd="<<descriptors()<<std::endl;
  if(descriptors()!=fd)return 4;
 }
}
