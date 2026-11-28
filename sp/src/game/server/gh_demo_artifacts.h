#pragma once
#ifdef WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#endif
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
#ifdef WIN32
    HANDLE output=CreateFileA(temporary,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(output==INVALID_HANDLE_VALUE)return false;
    DWORD written=0;bool ok=WriteFile(output,data,(DWORD)length,&written,NULL)!=0&&written==length;
    if(ok)ok=FlushFileBuffers(output)!=0;
    if(!CloseHandle(output))ok=false;
    if(ok)ok=MoveFileA(temporary,destination)!=0;
    if(!ok)DeleteFileA(temporary);
    return ok;
#else
    int output=open(temporary,O_WRONLY|O_CREAT|O_EXCL,0644);
    if(output<0)return false;
    size_t done=0;bool ok=true;
    while(done<length) {
        ssize_t w=write(output,data+done,length-done);
        if(w<=0){ok=false;break;}
        done+=(size_t)w;
    }
    if(ok)ok=(fsync(output)==0);
    if(close(output)!=0)ok=false;
    if(ok) {
        // link()+unlink() preserves no-overwrite semantics like MoveFileA
        if(link(temporary,destination)==0) unlink(temporary);
        else ok=false;
    }
    if(!ok)unlink(temporary);
    return ok;
#endif
}
// Scan persisted reservations instead of keeping a process-local counter. Both
// files and empty/orphan directories occupy a number. CreateDirectory is the
// exclusive reservation if another recording races the scan.
inline bool ReserveRunFolder(const char* demos,char* out,size_t size,unsigned attempts=9999) {
    if(!out||!size)return false;out[0]=0;
    if(!demos||!*demos||strlen(demos)>=MAX_PATH||!attempts||attempts>9999)return false;
#ifdef WIN32
    const DWORD attrs=GetFileAttributesA(demos);
    if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return false;
    char pattern[MAX_PATH];if(!Join(demos,"/","myrun*",pattern,sizeof(pattern)))return false;
    WIN32_FIND_DATAA found;unsigned highest=0;
    HANDLE search=FindFirstFileA(pattern,&found);
    if(search!=INVALID_HANDLE_VALUE) {
        do {
            const unsigned number=GhDemoPath::RunFolderNumber(found.cFileName);
            if(number>highest)highest=number;
        } while(FindNextFileA(search,&found));
        const DWORD error=GetLastError();FindClose(search);
        if(error!=ERROR_NO_MORE_FILES)return false;
    } else if(GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    for(unsigned i=0;i<attempts&&highest<UINT_MAX;++i) {
        unsigned value=++highest;char number[11];number[10]=0;unsigned at=10;
        do { number[--at]=(char)('0'+value%10);value/=10; } while(value);
        char token[65],full[MAX_PATH];
        if(!Join("myrun","",number+at,token,sizeof(token))||strlen(token)>=size||
           !Join(demos,"/",token,full,sizeof(full)))return false;
        if(CreateDirectoryA(full,NULL)) { memcpy(out,token,strlen(token)+1);return true; }
        const DWORD error=GetLastError();
        if(error!=ERROR_ALREADY_EXISTS&&error!=ERROR_FILE_EXISTS)return false;
    }
    return false;
#else
    struct stat st;
    if(stat(demos,&st)!=0||!S_ISDIR(st.st_mode))return false;
    DIR* dir=opendir(demos);
    if(!dir)return false;
    unsigned highest=0;
    while(struct dirent* ent=readdir(dir)) {
        const unsigned number=GhDemoPath::RunFolderNumber(ent->d_name);
        if(number>highest)highest=number;
    }
    closedir(dir);
    for(unsigned i=0;i<attempts&&highest<UINT_MAX;++i) {
        unsigned value=++highest;char number[11];number[10]=0;unsigned at=10;
        do { number[--at]=(char)('0'+value%10);value/=10; } while(value);
        char token[65],full[MAX_PATH];
        if(!Join("myrun","",number+at,token,sizeof(token))||strlen(token)>=size||
           !Join(demos,"/",token,full,sizeof(full)))return false;
        if(mkdir(full,0755)==0) { memcpy(out,token,strlen(token)+1);return true; }
        if(errno!=EEXIST)return false;
    }
    return false;
#endif
}
// Snapshot a validated custom prefix before this call. Existing bare/default
// requests keep their monotonic myrunN sequence. Exclusive mkdir arbitrates
// parallel callers and overlapping prefix namespaces.
// The literal gh_demo_name setting "myrun" selects the historical default
// allocation sequence. This setting alias does not broaden folder-path syntax.
inline bool DefaultPrefixSetting(const char* raw) {
    return !raw||!*raw||GhDemoPath::SameNoCase(raw,"myrun");
}
inline bool ReserveSessionFolder(const char* demos,const char* prefix,char* out,size_t size,unsigned attempts=9999) {
    if(!out||!size)return false;out[0]=0;
    if(DefaultPrefixSetting(prefix))return ReserveRunFolder(demos,out,size,attempts);
    char base[41];if(!GhDemoPath::CustomPrefix(prefix,base,sizeof(base)))return false;
    if(!demos||!*demos||strlen(demos)>=MAX_PATH||!attempts||attempts>9999)return false;
#ifdef WIN32
    const DWORD attrs=GetFileAttributesA(demos);
    if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return false;
    char wildcard[43],pattern[MAX_PATH];
    if(!Join(base,"","*",wildcard,sizeof(wildcard))||!Join(demos,"/",wildcard,pattern,sizeof(pattern)))return false;
    WIN32_FIND_DATAA found;unsigned highest=0;bool any=false;
    HANDLE search=FindFirstFileA(pattern,&found);
    if(search!=INVALID_HANDLE_VALUE) {
        do { unsigned value=0;if(GhDemoPath::CustomOrdinal(found.cFileName,base,&value)) { any=true;if(value>highest)highest=value; } }
        while(FindNextFileA(search,&found));
        const DWORD error=GetLastError();FindClose(search);if(error!=ERROR_NO_MORE_FILES)return false;
    } else if(GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    if(any&&highest==UINT_MAX)return false;
    unsigned candidate=any?highest+1:0;
    for(unsigned i=0;i<attempts;++i) {
        char number[11];number[10]=0;unsigned at=10,value=candidate;
        if(value) { do { number[--at]=(char)('0'+value%10);value/=10; } while(value);while(10-at<2)number[--at]='0'; }
        char token[65],full[MAX_PATH];
        if(!Join(base,"",number+at,token,sizeof(token))||strlen(token)>=size||!GhDemoPath::SessionFolder(token)||
            !Join(demos,"/",token,full,sizeof(full)))return false;
        if(CreateDirectoryA(full,NULL)) { memcpy(out,token,strlen(token)+1);return true; }
        const DWORD error=GetLastError();if(error!=ERROR_ALREADY_EXISTS&&error!=ERROR_FILE_EXISTS)return false;
        if(candidate==UINT_MAX)return false;++candidate;
    }
    return false;
#else
    struct stat st;
    if(stat(demos,&st)!=0||!S_ISDIR(st.st_mode))return false;
    DIR* dir=opendir(demos);
    if(!dir)return false;
    unsigned highest=0;bool any=false;
    while(struct dirent* ent=readdir(dir)) {
        unsigned value=0;
        if(GhDemoPath::CustomOrdinal(ent->d_name,base,&value)) { any=true;if(value>highest)highest=value; }
    }
    closedir(dir);
    if(any&&highest==UINT_MAX)return false;
    unsigned candidate=any?highest+1:0;
    for(unsigned i=0;i<attempts;++i) {
        char number[11];number[10]=0;unsigned at=10,value=candidate;
        if(value) { do { number[--at]=(char)('0'+value%10);value/=10; } while(value);while(10-at<2)number[--at]='0'; }
        char token[65],full[MAX_PATH];
        if(!Join(base,"",number+at,token,sizeof(token))||strlen(token)>=size||!GhDemoPath::SessionFolder(token)||
            !Join(demos,"/",token,full,sizeof(full)))return false;
        if(mkdir(full,0755)==0) { memcpy(out,token,strlen(token)+1);return true; }
        if(errno!=EEXIST)return false;
        if(candidate==UINT_MAX)return false;++candidate;
    }
    return false;
#endif
}
#ifdef WIN32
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
#endif
// Copy only a closed canonical run. Publish a complete byte-exact file without
// replacing any existing artifact; no half-written .run is visible on failure.
inline bool CopyFinalizedRun(const char* source,const char* destination) {
    if(!source||!destination||!*source||!*destination||strlen(source)>=MAX_PATH)return false;
    char temporary[MAX_PATH];if(!Join(destination,"",".part",temporary,sizeof(temporary)))return false;
#ifdef WIN32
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
#else
    int input=open(source,O_RDONLY);
    if(input<0)return false;
    int output=open(temporary,O_WRONLY|O_CREAT|O_EXCL,0644);
    if(output<0) { close(input);return false; }
    struct stat st;bool ok=(fstat(input,&st)==0&&st.st_size>=0);
    off_t copied=0;
    unsigned char buffer[16384];
    while(ok) {
        ssize_t r=read(input,buffer,sizeof(buffer));
        if(r<0) { ok=false;break; }
        if(r==0)break;
        size_t done=0;
        while(done<(size_t)r) {
            ssize_t w=write(output,buffer+done,(size_t)r-done);
            if(w<=0) { ok=false;break; }
            done+=(size_t)w;
        }
        copied+=r;
    }
    ok=ok&&(copied==st.st_size);
    if(ok)ok=(fsync(output)==0);
    if(close(output)!=0)ok=false;
    if(close(input)!=0)ok=false;
    if(ok) {
        if(link(temporary,destination)==0) unlink(temporary);
        else ok=false;
    }
    if(!ok)unlink(temporary);
    return ok;
#endif
}
}
