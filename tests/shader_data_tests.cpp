#include "material_response_tests.hpp"
#include "../src/smaa_shader.hpp"
#include "../src/gl/shader_policy.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
using rf::gfx::detail::maySpecialize;
static_assert(rf::gfx::detail::sourceKey("v","f","","")==2903897599029358351ull);
static_assert(!maySpecialize("4.6 (Core Profile) Mesa 25.0.7",true));
static_assert(maySpecialize("4.6 (Core Profile) Mesa 25.0.7",false));
static_assert(maySpecialize("4.6.0 NVIDIA",true));

int main(int argc,char**argv){
 if(argc!=2)return 2;
 if(!material_test::run())return 1;
 std::ifstream f(argv[1],std::ios::binary);
 if(!f){std::cerr<<"Cannot read bundled SMAA source\n";return 2;}
 std::string original((std::istreambuf_iterator<char>(f)),{}),normalized;
 for(size_t i=0;i<original.size();i++){
  if(original[i]=='\r'&&i+1<original.size()&&original[i+1]=='\n')continue;
  normalized+=original[i];
 }
 if(normalized!=smaaReference){std::cerr<<"Embedded SMAA source changed or was truncated\n";return 1;}
 std::cout<<"Complete SMAA source preserved: "<<smaaReference.size()<<" bytes\n";
}
