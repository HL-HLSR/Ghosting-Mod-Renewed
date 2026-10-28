#ifndef GH_DEMO_RESTART_POLICY_H
#define GH_DEMO_RESTART_POLICY_H
#include <stddef.h>
#include <string.h>

// Attempt identity is separate from engine curtime, which legitimately rewinds
// at every quickload. Only a configured start save or return to the first map
// after leaving it closes an attempt. No filesystem, timer or engine calls.
class GhDemoRestartPolicy {
    char m_first[64], m_save[65], m_target[64];
    bool m_active, m_left, m_explicit, m_pending;
    static char Lower(char c) { return c>='A'&&c<='Z' ? char(c-'A'+'a') : c; }
    static bool Same(const char* a,const char* b) {
        if(!a||!b)return false;
        while(*a&&*b)if(Lower(*a++)!=Lower(*b++))return false;
        return *a==*b;
    }
    static bool Identifier(const char* in,char* out,size_t cap,bool save) {
        if(!in||!out||cap<2||strstr(in,".."))return false;
        size_t n=strlen(in);
        if(save&&n>4&&Same(in+n-4,".sav"))n-=4;
        if(!n||n>=cap)return false;
        for(size_t i=0;i<n;++i) {
            const char c=in[i];
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))return false;
        }
        memcpy(out,in,n);out[n]=0;return true;
    }
public:
    GhDemoRestartPolicy() { Clear(); }
    void Clear() { m_first[0]=m_save[0]=m_target[0]=0;m_active=m_left=m_explicit=m_pending=false; }
    void Start(const char* map,const char* configuredSave) {
        Clear();m_active=Identifier(map,m_first,sizeof(m_first),false);
        if(configuredSave&&!Identifier(configuredSave,m_save,sizeof(m_save),true))m_save[0]=0;
    }
    void SaveRequested(const char* save) {
        char normalized[65];
        m_explicit=m_active&&m_save[0]&&Identifier(save,normalized,sizeof(normalized),true)&&Same(normalized,m_save);
    }
    bool MapLoad(const char* map) {
        char normalized[64];
        if(!Identifier(map,normalized,sizeof(normalized),false)){m_explicit=false;return false;}
        // A pending restart belongs only to its destination, never the next map.
        if(m_pending&&!Same(normalized,m_target)){Clear();return false;}
        const bool restart=m_active&&Same(normalized,m_first)&&(m_explicit||m_left);
        m_explicit=false;
        if(restart) {
            memcpy(m_target,m_first,sizeof(m_target));m_active=false;m_pending=true;
        } else if(m_active&&!Same(normalized,m_first))m_left=true;
        return restart;
    }
    bool PendingFor(const char* map) const { return m_pending&&Same(map,m_target); }
    bool TargetFor(const char* map) const { return m_target[0]&&Same(map,m_target); }
    bool RearmFor(const char* map) { if(!TargetFor(map))return false;m_pending=true;return true; }
    void Consume() { m_pending=false; }
};
#endif
