#define SSR_TEST
#include "main.cpp"
#include <iostream>

namespace {
struct SessionTest {
    static inline Window* app=nullptr;
    static inline int step=0;
    static inline bool dismissed=false;
    static inline ULONGLONG deadline=0;
    static BOOL CALLBACK cancel(HWND dialog,LPARAM) {
        wchar_t type[64]{},caption[128]{};
        GetClassNameW(dialog,type,64);
        GetWindowTextW(dialog,caption,128);
        if (!wcscmp(type,L"#32770") && !wcscmp(caption,L"Сохранить запись") &&
            GetWindow(dialog,GW_OWNER)==app->hwnd && IsWindowVisible(dialog)) {
            PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);
            dismissed=true;
        }
        return TRUE;
    }
    static void CALLBACK drive(HWND,UINT,UINT_PTR timer,DWORD) {
        Window& w=*app;
        if (GetTickCount64()>deadline) {
            std::cerr<<"Timeout in step "<<step<<std::endl;
            ExitProcess(2);
        }
        if (step==0) {
            step=1;
            auto save=w.v.hit(291,61);
            if (save.act!=Act::Save) ExitProcess(3);
            w.activate(save);
            step=2;
        } else if (step==1) {
            EnumThreadWindows(GetCurrentThreadId(),cancel,0);
        } else if (step==2) {
            KillTimer(nullptr,timer);
            std::array<int16_t,2> data{};
            if (!dismissed || w.dialog || w.v.saving || w.v.clips.size()!=1 ||
                !w.v.clips[0]->path.empty() || !w.v.clips[0]->read(0,data.data(),1) ||
                data[0]!=42 || data[1]!=-42) ExitProcess(4);
            std::cout<<"PASS native Save As cancelled, clip intact\n";
            w.quit();
            if (w.v.panel!=Panel::ConfirmExit) ExitProcess(5);
            w.activate({Act::Cancel});
            if (w.v.panel!=Panel::Clips || w.v.clips.size()!=1) ExitProcess(6);
            w.quit();
            w.activate({Act::Confirm});
            step=3;
        }
    }
    static int test() {
        if (FindWindowW(windowClass,nullptr)) return 10;
        Window window;
        app=&window;
        auto clip=std::make_shared<Clip>(1);
        const int16_t samples[]={42,-42,123,-123};
        clip->append(samples,2);
        window.v.clips.push_back(clip);
        deadline=GetTickCount64()+12000;
        SetTimer(nullptr,0,80,drive);
        int code=window.run(GetModuleHandleW(nullptr));
        if (code || step!=3) return 7;
        std::cout<<"PASS unsaved exit warning, cancel exit, confirm discard\n";
        return 0;
    }
};
}
int main() {
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int result=SessionTest::test();
    CoUninitialize();
    return result;
}
