#pragma once
#include <stddef.h>
#include <vector>
#include <string.h>
namespace GhViewer {
// Read only the public block. No ghost allocation, simulation or encrypted
// verification parsing is needed to resolve an explicit gh_playdemo *.run.
template<class Reader> bool ExtractRunPlaylist(Reader& in,std::vector<unsigned char>& output) {
    output.clear();
    if(in.Remaining()>256u*1024u*1024u)return false;
    unsigned char header[10];
    if(!in.Read(header,sizeof(header))||header[0]!=0xaf||header[1]<2||header[1]>0x0a||header[2]!=0)return false;
    const unsigned version=header[1];bool done=false;
    for(unsigned frame=0;frame<4000000&&!done;++frame) {
        unsigned char length=0;char map[256];
        if(!in.Read(&length,1)||!in.Read(map,length))return false;
        map[length]=0;
        if(length&&memchr(map,0,length))return false;
        done=length==4&&(map[0]=='D'||map[0]=='d')&&(map[1]=='O'||map[1]=='o')&&
            (map[2]=='N'||map[2]=='n')&&(map[3]=='E'||map[3]=='e');
        if(!in.Read(&length,1)||!in.Skip(length))return false;
        if(!in.Skip(version>=4?25:20))return false; // time, position, yaw [+pitch, weapon]
        if(version>=5&&!in.Skip(8))return false;
        if(version>=6) {
            if(!in.Read(&length,1))return false;
            if(length&&!in.Skip((size_t)length+24))return false;
        }
        if(version>=7&&!in.Skip(1))return false;
        if(version>=3&&!in.Skip(1))return false;
        if(version>=8&&!in.Skip(version>=9?4:2))return false;
    }
    if(!done)return false;
    const size_t tailBytes=in.Remaining();if(tailBytes>8u*1024u*1024u)return false;
    bool found=false;
    for(unsigned block=0;block<65536;++block) {
        unsigned char type=0,shortLength[2];
        if(!in.Read(&type,1))return false;
        if(type==0xff)return found&&!in.Remaining();
        if(!in.Read(shortLength,2))return false;
        size_t length=shortLength[0]+((size_t)shortLength[1]<<8);
        if(length==65535&&version>=0x0a) {
            unsigned char wide[4];if(!in.Read(wide,4))return false;
            length=wide[0]+((size_t)wide[1]<<8)+((size_t)wide[2]<<16)+((size_t)wide[3]<<24);
        }
        if(length>in.Remaining())return false;
        if(type==0x28) {
            if(found||length<12||length>1024u*1024u)return false;
            found=true;output.resize(length);
            if(!in.Read(&output[0],length)||memcmp(&output[0],"GHPL",4))return false;
        } else if(!in.Skip(length))return false;
    }
    return false;
}
}
