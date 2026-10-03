// Scene-shader classification for per-draw projection jitter (ADR-0024 step d, v2).
// Ported unchanged in logic from Nexus 2615 "MGSV DLSS" mod-source/scene_shader.hpp (0BSD,
// "MGSV DLSS research contributors"). A vertex shader is a "scene projector" when it reads the
// 480-byte cPSScene/cVSScene at b2 and its SV_Position.xy provably derives from POSITION and the
// current projection rows (cb2[0..7]); a pixel shader "reconstructs" when it reads those rows (or row 28).
#pragma once
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace mgsv_scene_shader {
struct Classification { bool scene=false,usesProjection=false,vertexProjector=false,reconstructPS=false;std::string reason; };
inline std::string Lower(std::string s){for(char& c:s)c=(char)std::tolower((unsigned char)c);return s;}
inline std::string Trim(std::string s){auto a=s.find_first_not_of(" \t\r\n");if(a==s.npos)return{};return s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
inline std::string Disassembly(const void*b,size_t n){Microsoft::WRL::ComPtr<ID3DBlob>x;if(FAILED(D3DDisassemble(b,n,0,nullptr,&x))||!x)return{};return std::string((const char*)x->GetBufferPointer(),x->GetBufferSize());}
struct ReflectionInfo {bool scene=false,positionIn=false,vertexId=false,svPositionOut=false;UINT positionRegister=0,outputRegister=0;};
inline ReflectionInfo Reflect(const void*bytes,size_t size){
    ReflectionInfo out;
    const GUID iid={0x8d536ca1,0x0cca,0x4956,{0xa8,0x37,0x78,0x69,0x63,0x75,0x55,0x84}};
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection>r;if(FAILED(D3DReflect(bytes,size,iid,(void**)&r)))return out;
    D3D11_SHADER_DESC sd{};if(FAILED(r->GetDesc(&sd)))return out;
    for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};if(FAILED(r->GetResourceBindingDesc(i,&b))||b.Type!=D3D_SIT_CBUFFER||b.BindPoint!=2)continue;D3D11_SHADER_BUFFER_DESC cb{};auto p=r->GetConstantBufferByName(b.Name);if(p&&SUCCEEDED(p->GetDesc(&cb))&&cb.Size==480)out.scene=true;}
    for(UINT i=0;i<sd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};if(FAILED(r->GetInputParameterDesc(i,&p)))continue;auto name=Lower(p.SemanticName?p.SemanticName:"");if(name=="position"){out.positionIn=true;out.positionRegister=p.Register;}if(name=="sv_vertexid")out.vertexId=true;}
    for(UINT i=0;i<sd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};if(SUCCEEDED(r->GetOutputParameterDesc(i,&p))&&p.SystemValueType==D3D_NAME_POSITION){out.svPositionOut=true;out.outputRegister=p.Register;}}
    return out;
}
// Component provenance: bit 1 = POSITION; bit 2 = current projection.
// A write to r0.z must not erase or taint the independent r0.xy values.
using Provenance=std::array<unsigned char,4>;
inline unsigned Component(char c){return c=='y'?1:c=='z'?2:c=='w'?3:0;}
inline int Register(std::string token,char kind){auto p=token.find_first_not_of(" -+|\t");if(p==token.npos||token[p]!=kind||p+1>=token.size()||!std::isdigit((unsigned char)token[p+1]))return -1;return std::atoi(token.c_str()+p+1);}
inline std::vector<std::string> Arguments(const std::string&s){std::vector<std::string>out;size_t start=0;int nested=0;for(size_t i=0;i<s.size();++i){if(s[i]=='('||s[i]=='[')++nested;if(s[i]==')'||s[i]==']')--nested;if(s[i]==','&&!nested){out.push_back(Trim(s.substr(start,i-start)));start=i+1;}}out.push_back(Trim(s.substr(start)));return out;}
inline int SceneRow(const std::string&t){auto p=t.find("cb2[");if(p==t.npos)return -1;p+=4;auto end=t.find(']',p);if(end==t.npos||end==p)return -1;for(size_t i=p;i<end;++i)if(!std::isdigit((unsigned char)t[i]))return -1;return std::atoi(t.c_str()+p);}
inline Provenance Source(const std::string&t,const std::vector<Provenance>&r,const ReflectionInfo&info){
    Provenance base{};int rn=Register(t,'r'),vn=Register(t,'v');int row=SceneRow(t);
    if(rn>=0&&size_t(rn)<r.size())base=r[rn];else if(vn==int(info.positionRegister)&&info.positionIn)base.fill(1);else if(row>=0&&row<8)base.fill(2);
    const auto dot=t.find('.');if(dot==t.npos)return base;std::string swizzle;for(size_t i=dot+1;i<t.size()&&std::string("xyzw").find(t[i])!=std::string::npos;++i)swizzle+=t[i];if(swizzle.empty())return base;
    Provenance out{};for(unsigned i=0;i<4;++i)out[i]=base[Component(swizzle[std::min<size_t>(i,swizzle.size()-1)])];return out;
}
inline Provenance PositionProvenance(const std::string&text,const ReflectionInfo&info,bool&usesProjection){
    std::vector<Provenance>r(4096);Provenance out{};std::istringstream lines(text);std::string line;
    while(std::getline(lines,line)){
        auto comment=line.find("//");if(comment!=line.npos)line.resize(comment);line=Trim(line);if(line.empty())continue;
        auto space=line.find_first_of(" \t");if(space==line.npos)continue;auto op=line.substr(0,space);if(op.rfind("dcl_",0)==0)continue;
        auto args=Arguments(line.substr(space+1));if(args.size()<2)continue;
        int dst=Register(args[0],'r'),output=Register(args[0],'o');if(dst<0&&output<0)continue;
        std::vector<Provenance>src;for(size_t i=1;i<args.size();++i){int row=SceneRow(args[i]);if((row>=0&&row<8)||row==28)usesProjection=true;src.push_back(Source(args[i],r,info));}
        Provenance value{};
        const bool dot=op=="dp2"||op=="dp3"||op=="dp4";
        if(dot){unsigned char flags=0;unsigned count=unsigned(op[2]-'0');for(auto s:src)for(unsigned k=0;k<count;++k)flags|=s[k];value.fill(flags);}
        else {for(unsigned k=0;k<4;++k)for(auto source:src)value[k]|=source[k];}
        if(dst>=4096)continue;if(dst<0&&output!=int(info.outputRegister))continue;
        auto& target=dst>=0?r[dst]:out;
        auto dotPos=args[0].find('.');std::string mask=dotPos==args[0].npos?"xyzw":args[0].substr(dotPos+1);
        for(char ch:mask)if(std::string("xyzw").find(ch)!=std::string::npos){auto k=Component(ch);target[k]=value[k];}
    }
    return out;
}
inline Classification ClassifyVertex(const void*b,size_t n){Classification o;auto r=Reflect(b,n);o.scene=r.scene;auto provenance=PositionProvenance(Lower(Disassembly(b,n)),r,o.usesProjection);o.vertexProjector=r.scene&&r.positionIn&&r.svPositionOut&&!r.vertexId&&provenance[0]==3&&provenance[1]==3;o.reason=o.vertexProjector?"current projection drives SV_Position.xy":"main-scene projection dependency not proven";return o;}
inline Classification ClassifyPixel(const void*b,size_t n){Classification o;auto r=Reflect(b,n);o.scene=r.scene;bool used=false;PositionProvenance(Lower(Disassembly(b,n)),r,used);o.usesProjection=used;o.reconstructPS=o.scene&&used;o.reason=o.reconstructPS?"scene projection read":"no current projection read";return o;}
}
