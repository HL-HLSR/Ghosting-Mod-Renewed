#pragma once
// Portable filename contract shared by the SDK host, provider and fixtures.
// No ABI structs, engine objects or filesystem search paths cross this helper.
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

namespace GhDemoPath {
inline bool Identifier(const char* p, size_t max) {
    if(!p||!*p||strlen(p)>max||strstr(p,".."))return false;
    for(;*p;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_'||*p=='-'||*p=='.'))return false;
    return true;
}
inline bool SafeStem(const char* p) { return Identifier(p,64); }
// A file name for the run copy beside its demos, for any player name: every byte
// Identifier() refuses (brackets, '!', spaces, UTF-8 or code-page letters) becomes
// '_', and so does every dot of the name before the extension, so ".." cannot
// form. The extension is kept; a long name is cut to 149 characters before it.
inline bool CleanLeaf(const char* leaf, char* out, size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    if(!leaf||!*leaf)return false;
    const char* dot=strrchr(leaf,'.');
    const size_t total=strlen(leaf),extension=dot?strlen(dot):0;
    if(extension>16)return false;
    const size_t limit=149;size_t base=total-extension;
    const bool empty=base==0;if(empty)base=3; // "run"
    if(base+extension>limit)base=limit-extension;
    if(base+extension>=capacity)return false;
    size_t n=0;
    for(size_t i=0;i<base;++i) {
        const char c=empty?"run"[i]:leaf[i];
        const bool keep=(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';
        out[n++]=keep?c:'_';
    }
    for(size_t i=0;i<extension;++i) {
        const char c=dot[i];
        const bool keep=(i==0&&c=='.')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';
        out[n++]=keep?c:'_';
    }
    out[n]=0;
    if(!Identifier(out,limit)) { out[0]=0;return false; }
    return true;
}
inline unsigned Digits(const char* p, unsigned n) {
    unsigned v=0;for(unsigned i=0;i<n;++i){if(p[i]<'0'||p[i]>'9')return UINT_MAX;v=v*10+(unsigned)(p[i]-'0');}return v;
}
inline bool DatedStem(const char* p) {
    if(!p)return false;const size_t n=strlen(p);if(n<23||n>28)return false;
    if(p[4]!='-'||p[7]!='-'||p[10]!='_'||p[13]!='-'||p[16]!='-'||p[19]!='-')return false;
    const unsigned year=Digits(p,4),month=Digits(p+5,2),day=Digits(p+8,2);
    if(year<1000||year>9999||month<1||month>12||day<1)return false;
    const unsigned days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    const unsigned leap=(year%4==0&&(year%100!=0||year%400==0))?1u:0u;
    if(day>days[month-1]+(month==2?leap:0))return false;
    if(Digits(p+11,2)>23||Digits(p+14,2)>59||Digits(p+17,2)>59||Digits(p+20,3)>999)return false;
    if(n==23)return true;
    if(p[23]!='-'||n==24||p[24]=='0')return false;
    const unsigned suffix=Digits(p+24,(unsigned)n-24);return suffix>=2&&suffix<=9999;
}
// New recordings use numbered folders. Keep the grammar distinct from legacy
// flat demo stems, and refuse zero, leading zeroes and integer overflow.
inline unsigned RunFolderNumber(const char* p) {
    if(!p)return 0;
    for(unsigned i=0;i<5;++i) {
        const char c=p[i]>='A'&&p[i]<='Z'?(char)(p[i]+('a'-'A')):p[i];
        if(c!="myrun"[i])return 0;
    }
    if(p[5]<'1'||p[5]>'9')return 0;
    unsigned value=0;
    for(p+=5;*p;++p) {
        if(*p<'0'||*p>'9')return 0;
        const unsigned digit=(unsigned)(*p-'0');
        if(value>(UINT_MAX-digit)/10)return 0;
        value=value*10+digit;
    }
    return value;
}
inline bool FolderStem(const char* p) { return RunFolderNumber(p)!=0||DatedStem(p); }
inline char LowerAscii(char c) { return c>='A'&&c<='Z'?(char)(c+('a'-'A')):c; }
inline bool SameNoCase(const char* a,const char* b) {
    while(*a&&*b) { if(LowerAscii(*a++)!=LowerAscii(*b++))return false; }return *a==*b;
}
inline bool DeviceName(const char* p) {
    if(SameNoCase(p,"con")||SameNoCase(p,"prn")||SameNoCase(p,"aux")||SameNoCase(p,"nul"))return true;
    if(strlen(p)!=4||p[3]<'0'||p[3]>'9')return false;
    return (LowerAscii(p[0])=='c'&&LowerAscii(p[1])=='o'&&LowerAscii(p[2])=='m')||
        (LowerAscii(p[0])=='l'&&LowerAscii(p[1])=='p'&&LowerAscii(p[2])=='t');
}
// Bytes of the UTF-8 character at s (1..4), 0 when it is not valid UTF-8.
inline size_t Utf8Length(const unsigned char* s,size_t left) {
    const unsigned char c=s[0];size_t n;unsigned least;
    if(c<0x80)return 1;
    if(c>=0xc2&&c<=0xdf){n=2;least=0x80;}
    else if(c>=0xe0&&c<=0xef){n=3;least=0x800;}
    else if(c>=0xf0&&c<=0xf4){n=4;least=0x10000;}
    else return 0;
    if(n>left)return 0;
    unsigned cp=c&(0x7fu>>n);
    for(size_t i=1;i<n;++i){if((s[i]&0xc0)!=0x80)return 0;cp=cp<<6|(s[i]&0x3f);}
    return cp<least||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)?0:n;
}
// The part before the first '.' is a Windows device: DeviceName, or COM/LPT
// with a superscript 1, 2 or 3 (U+00B9, U+00B2, U+00B3), reserved as well.
inline bool DeviceHead(const char* p) {
    char head[6];size_t n=0;
    for(;p[n]&&p[n]!='.';++n){if(n>=5)return false;head[n]=p[n];}
    head[n]=0;
    if(DeviceName(head))return true;
    if(n!=5||(unsigned char)head[3]!=0xc2)return false;
    const unsigned char sign=(unsigned char)head[4];
    return (sign==0xb9||sign==0xb2||sign==0xb3)&&
        ((LowerAscii(head[0])=='c'&&LowerAscii(head[1])=='o'&&LowerAscii(head[2])=='m')||
         (LowerAscii(head[0])=='l'&&LowerAscii(head[1])=='p'&&LowerAscii(head[2])=='t'));
}
// The <key> of runs/<key>_NNN.run for gh_name / gh_run_name, by the rules of the
// run zip's name label (module zip_name.h): space, control characters (C0, C1),
// bidi marks, <>:"/\|?* and bytes that are not UTF-8 become '_', no leading
// '.', a device name gets a leading '_', any alphabet kept. A name Windows
// refused left the run with no .run while the timer ran. No 32-character cap
// (gh_demo_start names reach 40); cut on a character boundary to fit `out`.
inline void RunKey(const char* name,char* out,size_t capacity) {
    if(!out||!capacity)return;out[0]=0;
    const unsigned char* p=(const unsigned char*)(name?name:"");
    size_t left=strlen((const char*)p),w=0;
    while(left) {
        size_t n=Utf8Length(p,left);
        const bool bad=!n||*p<0x20||*p==0x7f||strchr(" <>:\"/\\|?*",*p);
        if(bad)n=1;
        const unsigned cp=n==3&&p[0]==0xe2?0x2000u|(p[1]&0x3fu)<<6|(p[2]&0x3fu):0;
        const bool hidden=(n==2&&p[0]==0xc2&&p[1]<=0x9f)||cp==0x200e||cp==0x200f||
            (cp>=0x202a&&cp<=0x202e)||(cp>=0x2066&&cp<=0x2069);
        const size_t put=bad||hidden?1:n;
        if(w+put+2>capacity)break; // room for the NUL and a device '_'
        if(bad||hidden)out[w++]='_';else{memcpy(out+w,p,n);w+=n;}
        p+=n;left-=n;
    }
    out[w]=0;
    if(out[0]=='.')out[0]='_';
    if(DeviceHead(out)){memmove(out+1,out,w+1);out[0]='_';}
}
inline bool CustomToken(const char* p,size_t limit) {
    if(!p||!*p||strlen(p)>limit||DeviceName(p))return false;
    for(const char* q=p;*q;++q)if(!((*q>='a'&&*q<='z')||(*q>='A'&&*q<='Z')||(*q>='0'&&*q<='9')||*q=='_'||*q=='-'))return false;
    // Reserve the historical numeric namespace, including invalid old tokens.
    if(strlen(p)>=5&&LowerAscii(p[0])=='m'&&LowerAscii(p[1])=='y'&&LowerAscii(p[2])=='r'&&LowerAscii(p[3])=='u'&&LowerAscii(p[4])=='n') {
        const char* q=p+5;while(*q>='0'&&*q<='9')++q;if(!*q)return false;
    }
    // A malformed historical timestamp cannot become a custom session alias.
    if(strlen(p)>=11&&p[4]=='-'&&p[7]=='-'&&p[10]=='_')return false;
    return true;
}
inline bool CustomPrefix(const char* p,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    if(!CustomToken(p,40)||strlen(p)>=capacity)return false;
    for(size_t i=0;i<=strlen(p);++i)out[i]=LowerAscii(p[i]);return true;
}
inline bool SessionFolder(const char* p) { return FolderStem(p)||CustomToken(p,50); }
// Exact prefix plus canonical minimum-two-digit ordinal; the bare prefix is 0.
inline bool CustomOrdinal(const char* token,const char* prefix,unsigned* out) {
    if(!token||!prefix||!out)return false;const size_t n=strlen(prefix),m=strlen(token);
    if(m<n)return false;for(size_t i=0;i<n;++i)if(LowerAscii(token[i])!=LowerAscii(prefix[i]))return false;
    if(m==n) { *out=0;return true; }
    const char* p=token+n;const size_t digits=m-n;
    if(digits<2||(digits>2&&*p=='0'))return false;
    unsigned value=0;for(;*p;++p) { if(*p<'0'||*p>'9')return false;const unsigned d=(unsigned)(*p-'0');if(value>(UINT_MAX-d)/10)return false;value=value*10+d; }
    if(!value)return false;*out=value;return true;
}
inline bool SegmentLeaf(const char* p) {
    if(!p||strncmp(p,"segment",7))return false;
    p+=7;const char* first=p;while(*p>='0'&&*p<='9')++p;
    const unsigned n=(unsigned)(p-first);if(n<3||n>4)return false;
    const unsigned segment=Digits(first,n);if(!segment||segment>4096||(segment<1000?n!=3:n!=4))return false;
    if(*p=='_') {
        first=++p;if(*p=='0')return false;unsigned split=0;
        while(*p>='0'&&*p<='9'){const unsigned digit=(unsigned)(*p-'0');if(split>(UINT_MAX-digit)/10)return false;split=split*10+digit;++p;}
        if(p==first||split<2)return false;
    }
    return !strcmp(p,".dem");
}
inline bool SafeFile(const char* p) {
    if(!p||strncmp(p,"demos/",6))return false;
    const char* leaf=p+6;const size_t n=strlen(leaf);if(n<=4||n>=150)return false;
    const char* slash=strchr(leaf,'/');
    if(!slash)return Identifier(leaf,149)&&!strcmp(leaf+n-4,".dem");
    const size_t folder=(size_t)(slash-leaf);if(folder>=65)return false;
    char stem[65];memcpy(stem,leaf,folder);stem[folder]=0;
    return SessionFolder(stem)&&SegmentLeaf(slash+1);
}
inline bool SegmentName(const char* stem, unsigned segment, char* out, size_t capacity, bool folder=false) {
    if(!out||!capacity)return false;out[0]=0;if(!(folder?SessionFolder(stem):SafeStem(stem))||!segment||segment>4096)return false;
    // Source bans CRT printf formatting through platform.h macros. Assemble
    // the exact bounded path without depending on SDK or CRT format symbols.
    char digits[10];size_t count=0;
    do { digits[count++]=(char)('0'+segment%10);segment/=10; } while(segment);
    while(count<3)digits[count++]='0';
    const char* middle=(folder||FolderStem(stem))?"/segment":"_seg";
    const size_t stemLength=strlen(stem),middleLength=strlen(middle);
    const size_t length=6+stemLength+middleLength+count;
    if(length>=capacity)return false;
    memcpy(out,"demos/",6);memcpy(out+6,stem,stemLength);memcpy(out+6+stemLength,middle,middleLength);
    for(size_t i=0;i<count;++i)out[6+stemLength+middleLength+i]=digits[count-1-i];
    out[length]=0;return true;
}
inline bool PlaylistName(const char* stem, char* out, size_t capacity, bool folder=false) {
    if(!out||!capacity)return false;out[0]=0;if(!(folder?SessionFolder(stem):SafeStem(stem)))return false;
    const char* suffix=(folder||FolderStem(stem))?"/run.ghplaylist":".ghplaylist";
    const size_t stemLength=strlen(stem),suffixLength=strlen(suffix),length=6+stemLength+suffixLength;
    if(length>=capacity)return false;
    memcpy(out,"demos/",6);memcpy(out+6,stem,stemLength);memcpy(out+6+stemLength,suffix,suffixLength+1);
    return true;
}
}
