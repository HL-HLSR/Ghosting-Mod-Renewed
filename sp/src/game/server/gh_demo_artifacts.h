#pragma once
#include <windows.h>
#include "gh_demo_paths.h"
namespace GhDemoArtifact {
// Keep this header usable after Source's platform.h bans CRT printf symbols.
inline bool Join(const char* first,const char* separator,const char* last,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;if(!first||!separator||!last)return false;
    const size_t a=strlen(first),b=strlen(separator),c=strlen(last);
    if(a>=capacity||b>=capacity-a||c>=capacity-a-b)return false;
    memcpy(out,first,a);memcpy(out+a,separator,b);memcpy(out+a+b,last,c+1);return true;
}
inline bool FixedDigits(char* out,unsigned value,unsigned count) {
    while(count) { out[--count]=(char)('0'+value%10);value/=10; }return value==0;
}
inline bool WriteFinalizedArtifact(const char* destination,const unsigned char* data,size_t length) {
    if(!destination||!*destination||!data||!length||length>0x7fffffffu)return false;
    char temporary[MAX_PATH];if(!Join(destination,"",".part",temporary,sizeof(temporary)))return false;
    HANDLE output=CreateFileA(temporary,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(output==INVALID_HANDLE_VALUE)return false;
    DWORD written=0;bool ok=WriteFile(output,data,(DWORD)length,&written,NULL)!=0&&written==length;
    if(ok)ok=FlushFileBuffers(output)!=0;
    if(!CloseHandle(output))ok=false;
    if(ok)ok=MoveFileA(temporary,destination)!=0;
    if(!ok)DeleteFileA(temporary);
    return ok;
}
// Reserve the directory itself, including empty/orphan directories and files.
// CREATE_NEW semantics matter: wall time can repeat across resets and DST.
inline bool ReserveFolder(const char* demos,const SYSTEMTIME& now,char* out,size_t size,unsigned attempts=9999) {
    if(!out||!size)return false;out[0]=0;
    if(!demos||!*demos||strlen(demos)>=MAX_PATH||!attempts||attempts>9999)return false;
    const DWORD attrs=GetFileAttributesA(demos);if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return false;
    char base[]="0000-00-00_00-00-00-000";
    if(!FixedDigits(base,now.wYear,4)||!FixedDigits(base+5,now.wMonth,2)||!FixedDigits(base+8,now.wDay,2)||
       !FixedDigits(base+11,now.wHour,2)||!FixedDigits(base+14,now.wMinute,2)||!FixedDigits(base+17,now.wSecond,2)||
       !FixedDigits(base+20,now.wMilliseconds,3)||!GhDemoPath::DatedStem(base))return false;
    for(unsigned i=0;i<attempts;++i) {
        char token[65];
        if(i) {
            char number[11];number[10]=0;unsigned value=i+1,at=10;
            do { number[--at]=(char)('0'+value%10);value/=10; } while(value);
            if(!Join(base,"-",number+at,token,sizeof(token)))return false;
        } else if(!Join(base,"","",token,sizeof(token)))return false;
        const size_t length=strlen(token);if(length>=size)return false;
        char full[MAX_PATH];if(!Join(demos,"/",token,full,sizeof(full)))return false;
        if(CreateDirectoryA(full,NULL)) { memcpy(out,token,length+1);return true; }
        const DWORD error=GetLastError();if(error!=ERROR_ALREADY_EXISTS&&error!=ERROR_FILE_EXISTS)return false;
    }
    return false;
}
// Copy only a closed canonical run. Publish a complete byte-exact file without
// replacing any existing artifact; no half-written .run is visible on failure.
inline bool CopyFinalizedRun(const char* source,const char* destination) {
    if(!source||!destination||!*source||!*destination||strlen(source)>=MAX_PATH)return false;
    char temporary[MAX_PATH];if(!Join(destination,"",".part",temporary,sizeof(temporary)))return false;
    HANDLE input=CreateFileA(source,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(input==INVALID_HANDLE_VALUE)return false;
    HANDLE output=CreateFileA(temporary,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(output==INVALID_HANDLE_VALUE) { CloseHandle(input);return false; }
    LARGE_INTEGER expected={};bool ok=GetFileSizeEx(input,&expected)!=0;LONGLONG copied=0;
    unsigned char buffer[16384];
    while(ok) {
        DWORD read=0,written=0;if(!ReadFile(input,buffer,sizeof(buffer),&read,NULL)) { ok=false;break; }
        if(!read)break;
        if(!WriteFile(output,buffer,read,&written,NULL)||written!=read) { ok=false;break; }
        copied+=read;
    }
    ok=ok&&copied==expected.QuadPart;
    if(ok)ok=FlushFileBuffers(output)!=0;
    if(!CloseHandle(output))ok=false;
    if(!CloseHandle(input))ok=false;
    if(ok)ok=MoveFileA(temporary,destination)!=0; // deliberately no REPLACE_EXISTING
    if(!ok)DeleteFileA(temporary); // only the temp file this call created
    return ok;
}
}
