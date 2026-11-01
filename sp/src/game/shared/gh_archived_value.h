#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
// Read a numeric preference from engine-written config data. Never execute it.
namespace GhArchived {
inline bool Space(char c){return c==' '||c=='\t'||c=='\r';}
inline bool Token(const char*& p,const char* end,char* out,size_t cap){
    while(p<end&&Space(*p))++p;
    if(p==end||!cap)return false;bool quoted=*p=='"';if(quoted)++p;size_t n=0;
    while(p<end&&(quoted?*p!='"':!Space(*p))){
        if(*p=='\\'||*p==';'||n+1>=cap)return false;out[n++]=*p++;
    }
    if(quoted){if(p==end)return false;++p;}
    out[n]=0;return n!=0;
}
inline bool Same(const char* a,const char* b){
    for(;;++a,++b){char x=*a,y=*b;if(x>='A'&&x<='Z')x+=32;if(y>='A'&&y<='Z')y+=32;if(x!=y)return false;if(!x)return true;}
}
inline bool Integer(const char* data,size_t length,const char* name,int& value){
    if(!data||!name||length>256u*1024u)return false;
    const char* end=data+length;const char* p=data;bool found=false;
    if(length>=3&&(unsigned char)p[0]==0xef&&(unsigned char)p[1]==0xbb&&(unsigned char)p[2]==0xbf)p+=3;
    while(p<end&&*p){
        const char* line=p;while(p<end&&*p&&*p!='\n')++p;const char* stop=p;if(p<end&&*p=='\n')++p;
        char key[80],raw[64];const char* at=line;
        if(!Token(at,stop,key,sizeof(key))||!Same(key,name)||!Token(at,stop,raw,sizeof(raw)))continue;
        while(at<stop&&Space(*at))++at;
        if(at<stop&&!(stop-at>=2&&at[0]=='/'&&at[1]=='/'))continue;
        // Source stores atof(value) as float and derives GetInt/GetBool from it.
        char* tail=NULL;const float number=(float)strtod(raw,&tail);
        if(!tail||tail==raw||*tail||!(number>=-2147483648.0f&&number<2147483648.0f))continue;
        value=(int)number;found=true;
    }
    return found;
}
}
