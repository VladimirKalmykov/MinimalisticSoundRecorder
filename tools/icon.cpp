#include "draw.h"
#include <fstream>

#pragma pack(push,2)
struct Entry {
    BYTE w,h,palette,zero;
    WORD planes,depth;
    DWORD size,offset;
};
#pragma pack(pop)

int main() {
    Graphics g;
    Canvas canvas(g);
    const WORD sizes[]={16,24,32,48,64,128,256};
    constexpr WORD count=WORD(std::size(sizes));
    Entry entries[count]{};
    DWORD offset = 6+sizeof(entries);
    for (int i=0;i<count;++i) {
        auto n=sizes[i];
        DWORD bytes=40+n*n*4+(n+31)/32*4*n;
        entries[i]={BYTE(n),BYTE(n),0,0,1,32,bytes,offset};
        offset+=bytes;
    }
    std::ofstream file("build/app.ico",std::ios::binary);
    WORD hdr[]={0,1,count};
    file.write((char*)hdr,6);
    file.write((char*)entries,sizeof(entries));
    for (auto n:sizes) {
        canvas.begin(32,32,n/32.f);
        canvas.mark();
        canvas.finish();
        BITMAPINFOHEADER b{};
        b.biSize=40; b.biWidth=n; b.biHeight=2*n; b.biPlanes=1; b.biBitCount=32;
        file.write((char*)&b,40);
        auto bits=static_cast<unsigned char*>(canvas.pixels);
        for(int j=n-1;j>=0;--j) {
            for (int k=0;k<n;++k) {
                auto p=bits+(j*n+k)*4;
                if (p[3]) for(int c=0;c<3;++c) p[c]=BYTE(std::min(255,p[c]*255/p[3]));
            }
            file.write((char*)(bits+j*n*4),n*4);
        }
        std::vector<char> mask((n+31)/32*4*n);
        file.write(mask.data(),mask.size());
    }
    return !file;
}
