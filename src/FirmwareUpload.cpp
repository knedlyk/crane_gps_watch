// Crane NB 900 GPS Method1 firmware upload.
// Reverse-engineered from the official GPS Master USB capture and proven
// Python updater. No firmware binaries or device-specific settings included.
// This mode is intentionally separate from workout and AGPS operations.
#include "FirmwareUpload.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <set>
#include <stdexcept>
#include <vector>

#ifdef __linux__
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {
using Bytes = std::vector<unsigned char>;
constexpr unsigned FLASH_SIZE = 0x100000;
constexpr unsigned SECTOR = 0x1000;
constexpr unsigned BLOCK = 128;
constexpr unsigned FW2_SIZE = 0x25100;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

std::string hex(const Bytes& data, bool spaces = false) {
    std::ostringstream s;
    s << std::hex << std::setfill('0');
    for (size_t i = 0; i < data.size(); ++i) {
        if (spaces && i) s << ' ';
        s << std::setw(2) << unsigned(data[i]);
    }
    return s.str();
}

std::string hexAddress(unsigned addr, unsigned width = 5) {
    std::ostringstream s;
    s << std::hex << std::setw(width) << std::setfill('0') << addr;
    return s.str();
}
Bytes slice(const Bytes& b, size_t start, size_t end) {
    require(start <= end && end <= b.size(), "invalid byte range");
    return Bytes(b.begin()+start, b.begin()+end);
}
void append(Bytes& a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); }
Bytes textBytes(const std::string& s) { return Bytes(s.begin(),s.end()); }

uint32_t le32(const Bytes& b, size_t off) {
    require(off+4 <= b.size(), "truncated FW2 header");
    return uint32_t(b[off]) | (uint32_t(b[off+1])<<8) |
           (uint32_t(b[off+2])<<16) | (uint32_t(b[off+3])<<24);
}

uint32_t ror(uint32_t x,unsigned n) { return (x>>n)|(x<<(32-n)); }

// FIPS 180-4 SHA-256, implemented locally to avoid adding a runtime/build
// crypto dependency to this C++11 client. All inputs are bounded files.
std::string sha256(const Bytes& data) {
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                   0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    Bytes b=data;
    uint64_t bits=static_cast<uint64_t>(b.size())*8;
    b.push_back(0x80);
    while (b.size()%64 != 56) b.push_back(0);
    for (int i=7;i>=0;--i) b.push_back(static_cast<unsigned char>(bits>>(i*8)));
    for (size_t off=0;off<b.size();off+=64) {
        uint32_t w[64];
        for(unsigned i=0;i<16;++i) {
            size_t p=off+4*i;
            w[i]=(uint32_t(b[p])<<24)|(uint32_t(b[p+1])<<16)|(uint32_t(b[p+2])<<8)|b[p+3];
        }
        for(unsigned i=16;i<64;++i) {
            uint32_t s0=ror(w[i-15],7)^ror(w[i-15],18)^(w[i-15]>>3);
            uint32_t s1=ror(w[i-2],17)^ror(w[i-2],19)^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t a=h[0],bb=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for(unsigned i=0;i<64;++i) {
            uint32_t s1=ror(e,6)^ror(e,11)^ror(e,25);
            uint32_t t1=hh+s1+((e&f)^(~e&g))+k[i]+w[i];
            uint32_t s0=ror(a,2)^ror(a,13)^ror(a,22);
            uint32_t t2=s0+((a&bb)^(a&c)^(bb&c));
            hh=g;g=f;f=e;e=d+t1;d=c;c=bb;bb=a;a=t1+t2;
        }
        h[0]+=a;h[1]+=bb;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    std::ostringstream s; s << std::hex << std::setfill('0');
    for(auto x:h) s << std::setw(8) << x;
    return s.str();
}
uint32_t sum(const Bytes& data) {
    uint32_t c=0;
    for (auto v:data) c+=v;
    return c;
}
uint16_t sum16(const Bytes& data) { return static_cast<uint16_t>(sum(data)); }
uint32_t fw2Checksum(const Bytes& raw) {
    uint32_t c=0x5aa53968;
    for(size_t i=0;i<raw.size();++i) if(i<0x6c||i>=0x70) c=((c<<8)|(c>>24))^raw[i];
    return c;
}
Bytes loadFile(const std::string& path, size_t expected) {
    std::ifstream in(path.c_str(), std::ios::binary|std::ios::ate);
    require(bool(in),"cannot open file '"+path+"'");
    require(in.tellg()==static_cast<std::streamoff>(expected),"unexpected file size: "+path);
    Bytes b(expected);
    in.seekg(0);
    require(bool(in.read(reinterpret_cast<char*>(b.data()),b.size())),"cannot read "+path);
    // Refuse a file which was extended while reading.
    require(in.peek()==std::char_traits<char>::eof() && !in.bad(),"file changed while reading: "+path);
    return b;
}

// Version strings are read from the decoded program, not the filename.
bool digit(char c) { return c>='0' && c<='9'; }
bool validVersion(const std::string& v) {
    if(v.size()!=16 || !digit(v[0]) || v[1]!='.' ||
       !digit(v[2]) || !digit(v[3]) || v[4]!='.' ||
       !digit(v[5]) || !digit(v[6]) || v[7]!='_' ||
       v[13]!='_' || !digit(v[14]) || !digit(v[15])) return false;
    for(size_t i=8;i<13;++i)
        if(!digit(v[i]) && !(v[i]>='A' && v[i]<='Z')) return false;
    return true;
}

struct Firmware {
    std::string version,digest;
    Bytes stage,main,languages,service;
};

// Accept any FW2 image in the supported Method1 layout, including custom
// builds. The SHA256 is informational, not an allowlist or authenticity check.
Firmware loadFirmware(const std::string& path) {
    Bytes raw=loadFile(path,FW2_SIZE);
    Firmware fw;
    fw.digest=sha256(raw);
    Bytes signature=textBytes("<<Watch Firmware Header v1.3");
    require(std::equal(signature.begin(),signature.end(),raw.begin()),"unknown FW2 header");
    require(fw2Checksum(raw)==le32(raw,0x6c),"FW2 container checksum mismatch");
    require(le32(raw,0xb4)==0x20000 && le32(raw,0xb8)==0x100,
            "unsupported FW2 program length or header offset");
    require(raw[0xc8]=='M' && raw[0xc9]=='Z',"unknown FW2 model marker");
    std::string model(raw.begin()+0xca,raw.begin()+0xcf);
    // Look for the supported decoder table anywhere in the 8 KiB plaintext
    // stage, so a different linker layout does not require a new key offset.
    Bytes key;
    for(unsigned off=0x100;off+320<=0x2100;++off) {
        Bytes candidate=slice(raw,off,off+320);
        if(sha256(candidate)=="e0272513dc32338593aef68866180688f69754c0fd5162b6af2d138f18b9cfe6")
            key=candidate;
    }
    require(!key.empty(),"unknown FW2 decoder table; unsupported encoding");
    fw.stage=slice(raw,0x100,0x2100);
    fw.main=slice(raw,0x2100,0x20100);
    fw.languages=slice(raw,0x20100,0x25100);
    Bytes decoded=fw.stage;
    for(size_t i=0;i<fw.main.size();++i) {
        unsigned v=fw.main[i],k=key[(i+192)%320],op=(i%64)%3;
        decoded.push_back(static_cast<unsigned char>(op==0?v-k:op==1?v+k:v^k));
    }
    require(sum(decoded)==le32(raw,0xb0),"decoded program checksum mismatch");
    std::set<std::string> versions;
    for(size_t i=0;i+16<=decoded.size();++i) {
        if(!digit(decoded[i]) || decoded[i+1]!='.') continue;
        std::string v(decoded.begin()+i,decoded.begin()+i+16);
        if(validVersion(v) && v.substr(8,5)==model) versions.insert(v);
    }
    require(versions.size()==1,"missing or ambiguous embedded firmware version matching FW2 header");
    fw.version=*versions.begin();
    require(slice(decoded,decoded.size()-4,decoded.size())==Bytes(4,0xff),
            "refusing changes to MCU flash protection bytes");
    fw.service=Bytes(SECTOR,0xff);
    uint16_t cs=sum16(fw.stage);
    fw.service[0]=cs&255; fw.service[1]=cs>>8;
    return fw;
}

Bytes address(unsigned addr) {
    require(addr<FLASH_SIZE,"address outside flash");
    return Bytes{static_cast<unsigned char>(addr),static_cast<unsigned char>(addr>>8),
                 static_cast<unsigned char>(addr>>16)};
}
Bytes request(unsigned char op,unsigned addr) {
    Bytes b{op}; append(b,address(addr)); return b;
}
Bytes readRequest(unsigned addr) {
    require(addr%BLOCK==0 && addr<=FLASH_SIZE-BLOCK,"invalid read address");
    Bytes b=request(0x12,addr); b.push_back(BLOCK);return b;
}
Bytes commitRequest(const Firmware& fw) {
    uint16_t c=sum16(fw.main);
    Bytes b=request(0x16,0x20000);
    append(b,Bytes{2,static_cast<unsigned char>(c),static_cast<unsigned char>(c>>8)});
    return b;
}
Bytes frame(const Bytes& body) {
    require(!body.empty()&&body.size()<=2048,"invalid protocol body length");
    unsigned n=body.size(),c=sum(body)&0x7fff;
    Bytes b{0xa0,0xa2,static_cast<unsigned char>(n>>8),static_cast<unsigned char>(n)};
    append(b,body);
    append(b,Bytes{static_cast<unsigned char>(c>>8),static_cast<unsigned char>(c),0xb0,0xb3});
    return b;
}
void printFirmware(const Firmware& fw) {
    std::cout << "Firmware: " << fw.version
              << " (FW2 v1.3; authenticity not verified)" << '\n'
              << "SHA256: " << fw.digest << "\nFW2 size: " << FW2_SIZE
              << "\nFW2 container checksum: OK\nDecoded program checksum: OK"
              << "\nMCU flash protection bytes: unchanged (FF FF FF FF)"
              << "\nStaged 8 KiB checksum: 0x" << hexAddress(sum16(fw.stage),4)
              << "\nMain 120 KiB checksum: 0x" << hexAddress(sum16(fw.main),4)
              << "\nFinal frame: " << hex(frame(commitRequest(fw)),true)
              << "\nOfficial update affects settings, activity indexes, AGPS and other data."
              << std::endl;
}

#ifdef __linux__

const Bytes VERSION_REPLY={0x11,'V','e','r','1','.','2','0'};
const Bytes DEVICE_INFO_REPLY={0x2d,0,0,0,1,0,0x84,3,0,0};

std::runtime_error sysError(const std::string& message) {
    int code=errno;
    return std::runtime_error(message+": "+std::strerror(code));
}

// Transport kept local to firmware mode: exact deadlines, advisory lock,
// saved termios and no DTR/RTS ioctls, like the proven Python updater.
// Independent of the workout parser and its debug tx.txt logger.
class Link {
    int fd=-1;
    struct termios saved;
    bool restore=false;
    using Clock=std::chrono::steady_clock;
    Link(const Link&)=delete;
    Link& operator=(const Link&)=delete;
public:
    explicit Link(const std::string& path) {
        fd=::open(path.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK);
        if(fd<0) throw sysError("cannot open serial device "+path);
        try {
            struct stat st;
            if(fstat(fd,&st)!=0) throw sysError("cannot stat serial device");
            require(S_ISCHR(st.st_mode),"not a serial character device");
            if(flock(fd,LOCK_EX|LOCK_NB)!=0) throw sysError("serial device lock failed");
            if(tcgetattr(fd,&saved)!=0) throw sysError("tcgetattr");
            restore=true;
            struct termios config=saved;
            cfmakeraw(&config);
            config.c_iflag=0;config.c_oflag=0;config.c_lflag=0;
            config.c_cflag&=~(CSIZE|PARENB|CSTOPB|CRTSCTS);
            config.c_cflag|=CS8|CLOCAL|CREAD;
            config.c_cc[VMIN]=1;config.c_cc[VTIME]=0;
            if(cfsetispeed(&config,B115200)!=0||cfsetospeed(&config,B115200)!=0||
               tcsetattr(fd,TCSANOW,&config)!=0) throw sysError("configure serial device");
        } catch(...) { closePort();throw; }
    }
    ~Link() { closePort(); }
    Bytes command(const Bytes& body) {
        Bytes out=frame(body);
        transfer(out.data(),out.size(),false);
        Bytes hdr(4);
        transfer(hdr.data(),hdr.size(),true);
        require(hdr[0]==0xa0&&hdr[1]==0xa2,"invalid serial frame header");
        unsigned n=(unsigned(hdr[2])<<8)|hdr[3];
        require(n>=1&&n<=2048,"invalid serial frame length");
        Bytes rest(n+4);
        transfer(rest.data(),rest.size(),true);
        Bytes reply=slice(rest,0,n);
        append(hdr,rest);
        require(hdr==frame(reply),"serial frame checksum/trailer mismatch");
        require(reply[0]==body[0]+1,"unexpected reply opcode 0x"+hexAddress(reply[0],2)+
                ", expected 0x"+hexAddress(body[0]+1,2));
        return reply;
    }
private:
    void closePort() noexcept {
        if(fd>=0) {
            if(restore) tcsetattr(fd,TCSANOW,&saved);
            ::close(fd);
            fd=-1;restore=false;
        }
    }
    void transfer(unsigned char* b,size_t n,bool read) {
        auto deadline=Clock::now()+std::chrono::seconds(10);
        size_t done=0;
        short event=read?POLLIN:POLLOUT;
        while(done<n) {
            auto remaining=deadline-Clock::now();
            if(remaining<=Clock::duration::zero())
                throw std::runtime_error("serial timeout after "+std::to_string(done)+"/"+std::to_string(n)+" bytes");
            int ms=static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count())+1;
            struct pollfd p={fd,event,0};
            int r=poll(&p,1,ms);
            if(r<0) {
                if(errno==EINTR) continue;
                throw sysError("serial poll");
            }
            if(r==0) continue;
            if(!(p.revents&event)) throw std::runtime_error("serial device disconnected");
            ssize_t count=read ? ::read(fd,b+done,n-done) : ::write(fd,b+done,n-done);
            if(count<0) {
                if(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK) continue;
                throw sysError("serial transfer");
            }
            require(count>0,"serial connection closed");
            done+=static_cast<size_t>(count);
        }
    }
};

Bytes readRegion(Link& link,unsigned start,unsigned length,bool progress=false) {
    require(start%BLOCK==0 && length%BLOCK==0 && length>=BLOCK &&
            start<=FLASH_SIZE && length<=FLASH_SIZE-start,"invalid flash read region");
    Bytes data;
    data.reserve(length);
    for(unsigned a=start;a<start+length;a+=BLOCK) {
        Bytes r=link.command(readRequest(a));
        require(r.size()==BLOCK+1,"invalid flash read reply length at 0x"+hexAddress(a));
        data.insert(data.end(),r.begin()+1,r.end());
        if(progress&&(data.size()%0x10000==0||data.size()==length))
            std::cout << "  backup " << data.size() << "/" << length << " bytes" << std::endl;
    }
    return data;
}

std::string currentVersion(const Bytes& s0,const Bytes& sff) {
    require(s0.size()==SECTOR&&sff.size()==SECTOR,"invalid settings sector size");
    std::string current(s0.begin()+0x60,s0.begin()+0x70);
    require(validVersion(current),"unsupported current version in sector zero");
    require(slice(s0,0xfc,0x100)==Bytes{0x3f,0,0,0},"unexpected sector zero layout flags");
    require((sff[0]<4||(sff[0]>=128&&sff[0]<132))&&sff[1]<=4&&sff[2]<=49,
            "unknown settings/language/timezone format");
    return current;
}

// A deterministic plan with expected reply bytes; the actual update sequence
// is exactly 1404 request/reply pairs from Method1. All device-specific
// settings are derived from this watch, never from a captured watch.
struct Step { Bytes tx,rx; std::string label; };
class Plan {
public:
    std::vector<Step> steps;
    void add(Bytes tx,Bytes rx,const std::string& label) { steps.push_back(Step{tx,rx,label}); }
    void reads(unsigned a,const Bytes& data) {
        for(size_t off=0;off<data.size();off+=BLOCK) {
            Bytes reply{0x13};append(reply,slice(data,off,off+BLOCK));
            add(readRequest(a+off),reply,"read "+hexAddress(a+off));
        }
    }
    void erase(unsigned a) {
        add(Bytes{0x24},Bytes{0x25},"prepare erase "+hexAddress(a));
        add(request(0x14,a),Bytes{0x15},"erase "+hexAddress(a));
    }
    void writes(unsigned a,const Bytes& data) {
        require(data.size()%BLOCK==0 && a%BLOCK==0 && a<=FLASH_SIZE &&
                data.size()<=FLASH_SIZE-a,"invalid write plan region");
        for(size_t off=0;off<data.size();off+=BLOCK) {
            Bytes tx=request(0x16,a+off);tx.push_back(BLOCK);
            append(tx,slice(data,off,off+BLOCK));
            add(tx,Bytes{0x17},"write "+hexAddress(a+off));
        }
    }
    void sector(unsigned a,const Bytes& data) {
        require(data.size()==SECTOR&&a%SECTOR==0,"invalid firmware sector");
        erase(a);writes(a,data);
    }
};
Plan buildPlan(const Firmware& fw,const Bytes& s0,const Bytes& sff) {
    currentVersion(s0,sff);
    Bytes new0=s0,newff=sff;
    // GPS Master Method1 sets the activity directory to empty.
    std::fill(new0.begin()+0xe0,new0.begin()+0x500,0xff);
    new0[0xe0]=0xfe;new0[0xfc]=0x3f;new0[0xfd]=new0[0xfe]=new0[0xff]=0;
    // Mark existing time/unit bits, language, timezone for restoration.
    newff[0]=0x80|(sff[0]&3);
    std::copy(new0.begin()+0x4c,new0.begin()+0x54,newff.begin()+4);
    std::copy(new0.begin()+0x48,new0.begin()+0x4b,newff.begin()+12);
    Plan p;
    p.add(Bytes{0x10},VERSION_REPLY,"version");
    p.add(Bytes{0x2c},DEVICE_INFO_REPLY,"device info");
    p.reads(0,s0);
    p.sector(0,new0);
    p.sector(0x22000,slice(fw.stage,0,SECTOR));
    p.sector(0x23000,slice(fw.stage,SECTOR,SECTOR*2));
    p.sector(0x24000,fw.service);
    for(unsigned i=0;i<5;++i) p.sector(0xf4000+i*SECTOR,slice(fw.languages,i*SECTOR,(i+1)*SECTOR));
    p.reads(0,new0);p.reads(0xff000,sff);
    p.sector(0xff000,newff);
    p.add(Bytes{0x28},Bytes{0x29},"firmware update mode transition");
    p.erase(0x1000);p.erase(0x2000);
    p.writes(0x2000,fw.main);
    p.add(commitRequest(fw),Bytes{0x17},"final firmware checksum / commit");
    require(p.steps.size()==1404,"unrecognized Method1 command count");
    return p;
}

std::string parentDirectory(const std::string& path) {
    auto p=path.find_last_of('/');
    return p==std::string::npos?".":p==0?"/":path.substr(0,p);
}
void checkBackupPath(const std::string& path) {
    struct stat st;
    if(lstat(path.c_str(),&st)==0) throw std::runtime_error("backup already exists; choose a NEW filename");
    if(errno!=ENOENT) throw sysError("cannot check backup path");
    require(stat(parentDirectory(path).c_str(),&st)==0&&S_ISDIR(st.st_mode),"backup directory does not exist");
}
void saveBackup(const std::string& path,const Bytes& data) {
    require(data.size()==FLASH_SIZE,"refusing incomplete backup");
    int fd=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
    if(fd<0) throw sysError("cannot create backup");
    try {
        size_t done=0;
        while(done<data.size()) {
            ssize_t n=::write(fd,data.data()+done,data.size()-done);
            if(n<0&&errno==EINTR) continue;
            if(n<=0) throw sysError("cannot write backup");
            done+=static_cast<size_t>(n);
        }
        if(fsync(fd)!=0) throw sysError("cannot sync backup");
    } catch(...) { ::close(fd);throw; }
    if(::close(fd)!=0) throw sysError("cannot close backup");
    int dir=::open(parentDirectory(path).c_str(),O_RDONLY|O_DIRECTORY);
    if(dir<0) throw sysError("cannot open backup directory");
    if(fsync(dir)!=0) {
        int error=errno;::close(dir);errno=error;throw sysError("cannot sync backup directory");
    }
    ::close(dir);
    require(loadFile(path,FLASH_SIZE)==data,"backup readback mismatch");
    std::cout << "Backup: " << path << "\nBackup SHA256: " << sha256(data)
              << "\nBackup includes private watch settings / workouts." << std::endl;
}

void runDevice(const Firmware& fw,const std::string& device,const std::string& backup,bool doWrite,bool allowCrossFlash) {
    if(doWrite) require(isatty(STDIN_FILENO),"--flash-firmware requires an interactive terminal");
    if(!backup.empty()) checkBackupPath(backup);
    Link link(device);
    bool destructive=false;
    size_t index=0;
    try {
        require(link.command(Bytes{0x10})==VERSION_REPLY,"unsupported serial version");
        std::cout << "Serial version: Ver1.20" << std::endl;
        Bytes info=link.command(Bytes{0x2c});
        std::cout << "Device info: " << hex(slice(info,1,info.size()),true) << std::endl;
        require(info==DEVICE_INFO_REPLY,"different device info; stop");
        Bytes s0,sff;
        if(!backup.empty()) {
            Bytes dump=readRegion(link,0,FLASH_SIZE,true);
            s0=slice(dump,0,SECTOR);
            sff=slice(dump,FLASH_SIZE-SECTOR,FLASH_SIZE);
            saveBackup(backup,dump);
        } else {
            s0=readRegion(link,0,SECTOR);sff=readRegion(link,0xff000,SECTOR);
        }
        std::string current=currentVersion(s0,sff);
        bool crossFlash=current.substr(8)!=fw.version.substr(8);
        std::cout << "Current firmware: " << current
                  << "\nExisting language=" << unsigned(sff[1]) << ", timezone=" << unsigned(sff[2])
                  << ", time/unit bits=" << unsigned(sff[0]&3) << std::endl;
        require(!crossFlash||allowCrossFlash,
                "different firmware variant: "+current+" -> "+fw.version+
                "; only use --allow-cross-flash if you have verified hardware compatibility");
        Plan plan=buildPlan(fw,s0,sff);
        std::cout << "Method1 plan: " << plan.steps.size()
                  << " commands, 12 erase requests, 1280 data frames + commit"
                  << "\nTarget firmware: " << fw.version << std::endl;
        if(crossFlash)
            std::cout << "WARNING: CROSS-FLASH " << current << " -> " << fw.version
                      << ". Hardware compatibility has NOT been verified." << std::endl;
        else
            std::cout << "Target is the same firmware variant." << std::endl;
        if(!doWrite) {
            std::cout << "READ-ONLY PREFLIGHT PASSED. No erase, write or update-mode commands sent." << std::endl;
            return;
        }
        std::cout << "\nWARNING: C++ firmware transport has not been tested on this watch."
                  << "\nActivities and AGPS may be erased. Failure can permanently brick the watch."
                  << "\nA full backup does not guarantee recovery. Disconnect other watches."
                  << "\nFully charge the watch, keep the cable still and disable suspend." << std::endl;
        std::cout << "Checksums do not prove firmware authenticity or hardware compatibility." << std::endl;
        std::string phrase=crossFlash?"CROSSFLASH "+current+" TO "+fw.version:"FLASH "+fw.version;
        std::string entered;
        std::cout << "Type " << phrase << " to start: " << std::flush;
        require(bool(std::getline(std::cin,entered))&&entered==phrase,"confirmation cancelled");
        for(index=0;index<plan.steps.size();++index) {
            const Step& s=plan.steps[index];
            unsigned op=s.tx[0];
            if(op==0x24||op==0x14||op==0x16||op==0x28) destructive=true;
            require(link.command(s.tx)==s.rx,"unexpected reply data at command "+std::to_string(index)+": "+s.label);
            if(op==0x14||op==0x28||index==plan.steps.size()-1)
                std::cout << "[" << index+1 << "/" << plan.steps.size() << "] " << s.label << ": ACK" << std::endl;
            else if(op==0x16 && s.tx[1]==0 && (s.tx[2]&0xf)==0)
                std::cout << "[" << index+1 << "/" << plan.steps.size() << "] " << s.label << std::endl;
        }
        std::cout << "All 1404 expected replies received, INCLUDING final checksum ACK."
                  << "\nWait for the watch to finish rebooting. Do not disconnect during reboot."
                  << "\nACK is not proof of activation. Check the watch and GPS date after reboot." << std::endl;
    } catch(...) {
        if(destructive)
            std::cerr << "STOPPED at command " << index << ": write phase started; do NOT retry blindly, "
                      << "reset or unplug while the watch is busy. Keep power connected. Save the terminal log."
                      << std::endl;
        throw;
    }
}
#endif // __linux__
} // namespace

void runFirmwareUpload(const std::string& firmware,const std::string& device,
                       const std::string& backup,bool doWrite,bool allowCrossFlash) {
    require(!firmware.empty(),"--firmware requires a nonempty filename");
    require(!doWrite||(!device.empty()&&device!="auto"&&!backup.empty()),
            "--flash-firmware requires an explicit --device and --firmware-backup");
    require(backup.empty()||(!device.empty()&&device!="auto"),
            "--firmware-backup requires an explicit --device");
    require(device!="auto","firmware mode does not support device autodetection");
    require(!allowCrossFlash||!device.empty(),"--allow-cross-flash requires an explicit --device");
    require(sha256(Bytes())=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"&&
            sha256(textBytes("abc"))=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "internal SHA256 self-test failed");
    Firmware fw=loadFirmware(firmware);
    printFirmware(fw);
    if(device.empty()) {
        std::cout << "OFFLINE DRY RUN: no serial device opened." << std::endl;
        return;
    }
#ifdef __linux__
    runDevice(fw,device,backup,doWrite,allowCrossFlash);
#else
    throw std::runtime_error("firmware serial access is implemented only for Linux");
#endif
}
