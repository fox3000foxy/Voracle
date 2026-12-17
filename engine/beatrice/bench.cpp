#include "stream.hpp"
#include <fstream>
#include <iostream>
#include <chrono>
#include <cmath>
int main(int argc,char** argv){
 if(argc!=6)return 1;
 beatrice::Stream s(argv[1],std::stoi(argv[2]));
 std::ifstream f(argv[4],std::ios::binary);
 std::ofstream o(argv[5],std::ios::binary);
 if(!f||!o)return 2;
 float x[160];size_t n=0,frames=0;double sum=0;
 auto t=std::chrono::steady_clock::now();
 while(f.read(reinterpret_cast<char*>(x),sizeof(x))){
  auto y=s.push(x,std::stoi(argv[3]));frames++;n+=y.size();
  for(float v:y)sum+=double(v)*v;
  o.write(reinterpret_cast<char*>(y.data()),y.size()*4);
 }
 double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();
 std::cout<<"speaker="<<argv[2]<<" frames="<<frames<<" samples="<<n<<" RTF="<<sec/(frames*.01)<<" RMS="<<std::sqrt(sum/n)<<"\n";
 std::cout<<"profile_ms phone="<<s.profile.phone<<" pitch="<<s.profile.pitch<<" vocoder="<<s.profile.vocoder<<" synth="<<s.profile.synth<<"\n";
 return !n||!std::isfinite(sum)||sum==0;
}
