#include "view.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

namespace {
constexpr auto title=L"Запись системного звука";
constexpr auto windowClass=L"SystemSoundRecorder.Bar.1";
constexpr auto prefs=L"Software\\SystemSoundRecorder";
constexpr UINT trayMsg=WM_APP+1, showMsg=WM_APP+2, savedMsg=WM_APP+3;
const UINT taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");

wstring setting(PCWSTR name) {
    wchar_t value[2048]{};
    DWORD n=sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,prefs,name,RRF_RT_REG_SZ,nullptr,value,&n)==ERROR_SUCCESS)
        return value;
    return {};
}

void store(PCWSTR name,const wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER,prefs,name,REG_SZ,value.c_str(),DWORD((value.size()+1)*sizeof(wchar_t)));
}

RECT workArea(POINT pt) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST),&info);
    return info.rcWork;
}

wstring choosePath(HWND hwnd,const Clip& clip) {
    ComPtr<IFileSaveDialog> dlg;
    check(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dlg)));
    COMDLG_FILTERSPEC filters[]={{L"Звук WAV (*.wav)",L"*.wav"}};
    check(dlg->SetFileTypes(1,filters));
    check(dlg->SetDefaultExtension(L"wav"));
    check(dlg->SetFileName(clip.suggested().c_str()));
    check(dlg->SetTitle(L"Сохранить запись"));
    FILEOPENDIALOGOPTIONS opts{};
    check(dlg->GetOptions(&opts));
    check(dlg->SetOptions(opts|FOS_FORCEFILESYSTEM|FOS_OVERWRITEPROMPT|FOS_STRICTFILETYPES|
        FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT));
    HRESULT result=dlg->Show(hwnd);
    if (result==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    check(result);
    ComPtr<IShellItem> file;
    check(dlg->GetResult(&file));
    PWSTR p=nullptr;
    check(file->GetDisplayName(SIGDN_FILESYSPATH,&p));
    wstring path=p;
    CoTaskMemFree(p);
    return path;
}

class Window {
#ifdef SSR_TEST
    friend struct SessionTest;
#endif
    HWND hwnd{},tip{};
    Graphics graphics;
    Canvas canvas{graphics},note{graphics};
    View v{canvas};
    Recorder recorder;
    Player player;
    LevelMeter meter;
    NOTIFYICONDATAW icon{sizeof(icon)};
    std::thread saving;
    wstring savePath;
    bool tray=false,dragging=false,dialog=false,dirty=true;
    bool warned=false;
    POINT pos{},anchor{};
    float scale=1;
    int sequence=1;
    ULONGLONG tipTime=0;
    int pix(float n) const { return int(std::lround(n*scale)); }
public:
    ~Window() {
        if (saving.joinable()) saving.join();
    }

    void showTip() {
        if (v.hover.tip.empty() || dialog || dragging || !IsWindowVisible(hwnd)) return;
        auto& s=v.hover.tip;
        float w=std::clamp(float(s.size())*7.8f+22,92.f,530.f);
        note.begin(int(w)+14,42,scale);
        note.surface(box(6,5,w,28),0x292E3B,7);
        note.text(s,box(13,5,w-14,28),12,ink::text,false,true);
        note.finish();
        POINT pt{};
        GetCursorPos(&pt);
        auto r=workArea(pt);
        pt.x=std::clamp<LONG>(pt.x-note.width/2,r.left,std::max(r.left,r.right-note.width));
        pt.y=pt.y+note.height+16>=r.bottom?pt.y-note.height-8:pt.y+16;
        note.apply(tip,pt.x,pt.y);
        ShowWindow(tip,SW_SHOWNOACTIVATE);
    }

    void resetMouse() {
        tipTime=0;
        ShowWindow(tip,SW_HIDE);
        v.hover={}; v.pressed={};
    }
    void switchPanel(Panel panel) {
        resetMouse();
        v.panel=panel;
        v.focus={};
        v.dropdown=0;
        dirty=true;
    }
    void info(wstring msg) {
        v.error=std::move(msg);
        if (!IsWindowVisible(hwnd)) show();
        switchPanel(Panel::Error);
    }

    void redraw() {
        dirty=false;
        if (!IsWindowVisible(hwnd)) return;
        v.draw(scale);
        auto r=workArea({pos.x+canvas.width/2,pos.y+pix(24)});
        pos.x=std::clamp<LONG>(pos.x,r.left-pix(v.pad),std::max(r.left-pix(v.pad),r.right-canvas.width+pix(v.pad)));
        pos.y=std::clamp<LONG>(pos.y,r.top-pix(v.pad),std::max(r.top-pix(v.pad),r.bottom-canvas.height+pix(v.pad)));
        canvas.apply(hwnd,pos.x,pos.y);
    }
    void show() {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) ShowWindow(hwnd,SW_RESTORE);
        SetForegroundWindow(hwnd);
        redraw();
    }
    void trayStatus(bool install=false) {
        wstring s=title;
        if (v.busy) {
            if (v.paused()) s=L"На паузе";
            else s=L"Идёт запись";
            if (v.warning()) s+=L" · до остановки "+durationText(v.time.limit-v.time.elapsed+audio::rate-1,true);
        }
        icon.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
        wcscpy_s(icon.szTip,s.c_str());
        if (install || !tray) tray=Shell_NotifyIconW(NIM_ADD,&icon)!=FALSE;
        else if (!Shell_NotifyIconW(NIM_MODIFY,&icon)) tray=Shell_NotifyIconW(NIM_ADD,&icon)!=FALSE;
    }
    void hide() {
        if (!tray) trayStatus(true);
        if (!tray) { info(L"Не удалось добавить значок в трей."); return; }
        switchPanel(Panel::Clips);
        meter.reset();
        ShowWindow(hwnd,SW_HIDE);
    }
    void quit() {
        if (v.saving) { info(L"Дождитесь окончания сохранения."); return; }
        if (v.busy || std::any_of(v.clips.begin(),v.clips.end(),[](auto& item){return item->path.empty();})) {
            if (!IsWindowVisible(hwnd)) show();
            switchPanel(Panel::ConfirmExit);
        } else DestroyWindow(hwnd);
    }
    void startSave(ClipPtr clip) {
        if (v.saving || dialog || !clip) return;
        resetMouse();
        try {
            dialog=true;
            savePath=choosePath(hwnd,*clip);
            dialog=false;
            if (savePath.empty()) return;
            v.saving=clip;
            saving=std::thread([this,clip] {
                bool ok=false;
                try { ok=clip->save(savePath); } catch (...) {}
                PostMessageW(hwnd,savedMsg,ok,0);
            });
        } catch (...) {
            dialog=false;
            v.saving.reset();
            info(L"Не удалось открыть окно сохранения или начать запись файла. Дорожка осталась в списке.");
        }
    }
    void stopPlay() {
        player.stop();
        v.playing.reset();
    }
    void toggleRecording() {
        if (v.busy) {
            recorder.stop();
        } else {
            stopPlay();
            meter.reset();
            v.peaks.fill(0);
            switchPanel(Panel::Clips);
            try {
                recorder.start(sequence,v.output,v.input,v.mic);
                v.busy=true;
                v.time=recorder.status();
                trayStatus();
                warned=false;
            } catch (...) {
                info(L"Невозможно создать временный файл. Проверьте доступ и свободное место.");
            }
        }
    }

    void deviceLists() {
        v.outputs=devices(eRender);
        v.inputs=devices(eCapture);
    }
    void scroll(int inc) {
        if (v.dropdown) {
            v.firstOption=std::clamp(v.firstOption+inc,0,int(v.choices().size())-v.optionCount());
        } else if (v.panel==Panel::Clips) v.scroll=std::clamp(v.scroll+inc,0,int(v.clips.size())-v.rows());
        resetMouse();
        v.focus={};
        dirty=true;
    }
    void remove(int index) {
        if (index<0 || index>=int(v.clips.size()) || v.clips[index]==v.saving) return;
        if (v.clips[index]==v.playing) stopPlay();
        v.clips.erase(v.clips.begin()+index);
        scroll(0);
        switchPanel(Panel::Clips);
    }
    void activate(Target target) {
        if (dialog || !IsWindowEnabled(hwnd)) return;
        resetMouse();
        v.focus={};
        dirty=true;
        int idx=target.id;
        ClipPtr item=(idx>=0 && idx<int(v.clips.size()))?v.clips[idx]:nullptr;
        switch(target.act) {
        case Act::Record: toggleRecording(); break;
        case Act::Pause:
            recorder.pause();
            v.time=recorder.status();
            trayStatus();
            break;
        case Act::Extend:
            if (recorder.extend()) {
                v.time=recorder.status();
                warned=false;
                trayStatus();
            }
            break;
        case Act::Mic:
            v.mic=!v.mic;
            if (v.busy) recorder.mic=v.mic;
            break;
        case Act::Settings:
            if (v.panel==Panel::Settings) switchPanel(Panel::Clips);
            else { switchPanel(Panel::Settings); deviceLists(); }
            break;
        case Act::Input: case Act::Output:
            if (v.busy) break;
            deviceLists();
            v.dropdown=target.act==Act::Output?1:2;
            v.firstOption=0;
            break;
        case Act::Select:
            if (!v.dropdown || idx<0 || idx>=int(v.choices().size())) break;
            if (v.dropdown==1) {
                v.output=v.outputs[idx].id;
                store(L"Output",v.output);
                v.peaks.fill(0);
                meter.reset();
            } else {
                v.input=v.inputs[idx].id;
                store(L"Input",v.input);
            }
            v.dropdown=0;
            break;
        case Act::Play:
            if (v.busy || !item) break;
            if (v.playing==item) stopPlay();
            else if (!player.play(item)) info(L"Не удалось воспроизвести запись. Проверьте устройство вывода.");
            v.playing=player.clip;
            break;
        case Act::Save: startSave(item); break;
        case Act::Folder:
            if (item && !item->path.empty()) {
                auto id=ILCreateFromPathW(item->path.c_str());
                if (!id || FAILED(SHOpenFolderAndSelectItems(id,0,nullptr,0)))
                    info(L"Не удалось найти файл в Проводнике.");
                if (id) ILFree(id);
            }
            break;
        case Act::Remove:
            if (!item || item==v.saving) break;
            if (item->path.empty()) { v.deleting=item->number; switchPanel(Panel::ConfirmRemove); }
            else remove(idx);
            break;
        case Act::Confirm:
            if (v.panel==Panel::ConfirmExit && !v.saving) { recorder.stop(); DestroyWindow(hwnd); }
            else if (v.panel==Panel::ConfirmRemove) {
                for (int i=0; i<int(v.clips.size());++i)
                    if (v.clips[i]->number==v.deleting) { remove(i); break; }
            }
            break;
        case Act::Cancel: switchPanel(Panel::Clips); break;
        case Act::Back:
            if (v.dropdown) v.dropdown=0;
            else switchPanel(Panel::Clips);
            break;
        case Act::Hide: hide(); break;
        case Act::Quit: quit(); break;
        case Act::Previous: scroll(-1); break;
        case Act::Next: scroll(1); break;
        default: break;
        }
    }

    void key(WPARAM code) {
        if (dialog) return;
        if (code==VK_ESCAPE) {
            if (v.panel==Panel::Clips) hide();
            else activate({Act::Back});
        } else if (code==VK_TAB || code==VK_UP || code==VK_DOWN) {
            auto& list=v.buttons;
            if (list.empty()) return;
            int n=int(list.size());
            int dir=(code==VK_UP || (code==VK_TAB && GetKeyState(VK_SHIFT)<0))?-1:1;
            auto i=std::find(list.begin(),list.end(),v.focus);
            int next=i==list.end()?(dir<0?n-1:0):(int(i-list.begin())+dir+n)%n;
            if (v.dropdown && i!=list.end() && i->act==Act::Select && (code==VK_UP || code==VK_DOWN)) {
                int index=std::clamp(i->id+dir,0,int(v.choices().size())-1);
                if (index<v.firstOption || index>=v.firstOption+v.optionCount()) scroll(dir);
                v.focus={Act::Select,index};
            } else v.focus=list[next];
            dirty=true;
        } else if ((code==VK_RETURN || code==VK_SPACE) && v.focus.act!=Act::None)
            activate(v.focus);
        else if (!v.modal() && code=='S' && GetKeyState(VK_CONTROL)<0 && !v.clips.empty()) {
            auto it=std::find_if(v.clips.begin(),v.clips.end(),[](auto& c){return c->path.empty();});
            startSave(it==v.clips.end()?v.clips.front():*it);
        }
    }

    void tick() {
        if (tipTime && GetTickCount64()>=tipTime) { tipTime=0; showTip(); }
        if (v.playing) {
            if (!player.pump()) info(L"Не удалось продолжить воспроизведение.");
            v.playing=player.clip;
            v.progress=player.progress();
            dirty=true;
        }
        if (v.busy) {
            auto before=v.time;
            v.time=recorder.status();
            if (recorder.micFailed.exchange(false)) {
                v.mic=false;
                info(L"Микрофон недоступен. Запись системного звука продолжается. Проверьте устройство и разрешения Windows.");
            }
            if (recorder.finished()) {
                wstring message;
                auto item=recorder.collect(message);
                v.busy=false;
                v.time={};
                v.peaks.fill(0);
                v.focus={};
                resetMouse();
                if (item) {
                    ++sequence;
                    v.clips.insert(v.clips.begin(),item);
                    v.scroll=0;
                    if (!v.modal()) switchPanel(Panel::Clips);
                    if (before.atLimit() || item->length>=before.limit) show();
                }
                if (!message.empty()) info(message);
                trayStatus();
                dirty=true;
            } else {
                if (v.warning() && !warned) {
                    warned=true;
                    if (!IsWindowVisible(hwnd)) {
                        redrawHidden();
                        ShowWindow(hwnd,SW_SHOWNOACTIVATE);
                    }
                    if (GetForegroundWindow()!=hwnd) {
                        FLASHWINFO alert{sizeof(alert),hwnd,FLASHW_TRAY,3,0};
                        FlashWindowEx(&alert);
                    }
                }
                if (before.state!=v.time.state ||
                    (v.warning() && before.elapsed/audio::rate!=v.time.elapsed/audio::rate))
                    trayStatus();
                dirty|=before.elapsed!=v.time.elapsed || before.state!=v.time.state;
            }
        }
        if (IsWindowVisible(hwnd) && !v.paused()) {
            float value=v.busy?recorder.level():meter.get(v.output);
            if (value>0 || std::any_of(v.peaks.begin(),v.peaks.end(),[](float f){return f>0;})) {
                v.addLevel(value);
                dirty=true;
            }
        }
        if (dirty && !dragging) redraw();
    }
    void redrawHidden() {
        v.draw(scale);
        canvas.apply(hwnd,pos.x,pos.y);
    }
    void mouseMove(float x,float y) {
        if (dragging) {
            POINT pt;
            GetCursorPos(&pt);
            pos={pt.x-anchor.x,pt.y-anchor.y};
            SetWindowPos(hwnd,nullptr,pos.x,pos.y,0,0,SWP_NOZORDER|SWP_NOSIZE|SWP_NOACTIVATE);
            return;
        }
        Target target=v.hit(x,y);
        if (!(target==v.hover)) {
            ShowWindow(tip,SW_HIDE);
            v.hover=target;
            tipTime=target.tip.empty()?0:GetTickCount64()+500;
            dirty=true;
        }
        SetCursor(LoadCursorW(nullptr,target.act!=Act::None?IDC_HAND:y<=32?IDC_SIZEALL:IDC_ARROW));
        TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&t);
    }

    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        float x=GET_X_LPARAM(l)/scale-v.pad, y=GET_Y_LPARAM(l)/scale-v.pad;
        switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(hwnd,nullptr); return 0;
        case WM_TIMER: tick(); return 0;
        case WM_DPICHANGED:
            scale=LOWORD(w)/96.f;
            if (!dragging) {
                RECT r=*reinterpret_cast<RECT*>(l);
                pos={r.left,r.top};
            }
            dirty=true;
            return 0;
        case WM_MOUSEMOVE: mouseMove(x,y); return 0;
        case WM_MOUSELEAVE: resetMouse(); dirty=true; return 0;
        case WM_MOUSEWHEEL: scroll(GET_WHEEL_DELTA_WPARAM(w)>0?-1:1); return 0;
        case WM_LBUTTONDOWN:
            resetMouse(); v.focus={};
            v.pressed=v.hit(x,y);
            if (v.pressed.act==Act::None && y<=32) {
                GetCursorPos(&anchor);
                anchor.x-=pos.x; anchor.y-=pos.y;
                dragging=true;
            }
            SetCapture(hwnd);
            dirty=true;
            return 0;
        case WM_LBUTTONUP: {
            Target target=v.hit(x,y);
            bool run=!dragging && target==v.pressed && target.act!=Act::None;
            dragging=false;
            ReleaseCapture();
            v.pressed={};
            if (run) activate(target);
            if (IsWindow(hwnd)) redraw();
            return 0;
        }
        case WM_CAPTURECHANGED: dragging=false; v.pressed={}; dirty=true; return 0;
        case WM_RBUTTONUP:
            if (!v.modal()) switchPanel(v.panel==Panel::Menu?Panel::Clips:Panel::Menu);
            return 0;
        case WM_KEYDOWN: if (!(l & (1<<30)) || w==VK_UP || w==VK_DOWN) key(w); return 0;
        case WM_ACTIVATE:
            if (LOWORD(w)==WA_INACTIVE) {
                resetMouse();
                if (v.panel==Panel::Menu) switchPanel(Panel::Clips);
                dirty=true;
            }
            break;
        case WM_SYSCOMMAND: if ((w&0xfff0)==SC_MINIMIZE) { hide(); return 0; } break;
        case WM_CLOSE: quit(); return 0;
        case WM_DESTROY:
            recorder.stop();
            KillTimer(hwnd,1);
            if (tray) Shell_NotifyIconW(NIM_DELETE,&icon);
            PostQuitMessage(0);
            return 0;
        case trayMsg:
            if (l==WM_LBUTTONUP || l==WM_RBUTTONUP) {
                if (!v.modal()) switchPanel(l==WM_RBUTTONUP?Panel::Menu:Panel::Clips);
                show();
            }
            return 0;
        case showMsg: show(); return 0;
        case savedMsg:
            if (saving.joinable()) saving.join();
            if (w && v.saving) {
                // An explicitly confirmed overwrite can also replace an earlier
                // clip's only export. Keep that clip marked unsaved in this session.
                for (auto& item:v.clips) if (_wcsicmp(item->path.c_str(),savePath.c_str())==0)
                    item->path.clear();
                v.saving->path=savePath;
            }
            else info(L"Не удалось сохранить файл. Проверьте путь и свободное место. Запись осталась в списке.");
            v.saving.reset();
            dirty=true;
            return 0;
        default: if (msg==taskbarCreated) { trayStatus(true); return 0; }
        }
        return DefWindowProcW(hwnd,msg,w,l);
    }

    static LRESULT CALLBACK proc(HWND window,UINT msg,WPARAM w,LPARAM l) {
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd=window;
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window,msg,w,l);
        return self->message(msg,w,l);
    }
    int run(HINSTANCE instance) {
        WNDCLASSW wc{};
        wc.hInstance=instance;
        wc.lpszClassName=windowClass;
        wc.lpfnWndProc=proc;
        wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if (!RegisterClassW(&wc)) return 1;
        POINT pt{};
        GetCursorPos(&pt);
        RECT area=workArea(pt);
        if (!CreateWindowExW(WS_EX_LAYERED|WS_EX_APPWINDOW,windowClass,title,WS_POPUP,
            area.left+40,area.top+40,1,1,nullptr,nullptr,instance,this)) return 2;
        scale=GetDpiForWindow(hwnd)/96.f;
        pos={area.left+(area.right-area.left-pix(v.width+v.pad*2))/2,area.top+pix(56)};
        tip=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST|WS_EX_TRANSPARENT,
            L"STATIC",nullptr,WS_POPUP,0,0,1,1,hwnd,nullptr,instance,nullptr);
        icon.hWnd=hwnd;
        icon.uID=1;
        icon.hIcon=wc.hIcon;
        icon.uCallbackMessage=trayMsg;
        v.output=setting(L"Output");
        v.input=setting(L"Input");
        redrawHidden();
        ShowWindow(hwnd,SW_SHOWNORMAL);
        SetTimer(hwnd,1,33,nullptr);
        trayStatus(true);
        MSG msg;
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }
};
} // namespace

#ifndef SSR_TEST
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    FileHandle guard;
    guard.value=CreateMutexW(nullptr,FALSE,L"Local\\SystemSoundRecorder.Singleton.1");
    if (guard.value && GetLastError()==ERROR_ALREADY_EXISTS) {
        for (int i=0; i<80; ++i) {
            if (auto active=FindWindowW(windowClass,nullptr)) {
                DWORD pid=0;
                GetWindowThreadProcessId(active,&pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(active,showMsg,0,0);
                return 0;
            }
            Sleep(25);
        }
        return 1;
    }
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    int result=1;
    try {
        Window window;
        result=window.run(instance);
    } catch (...) {
        MessageBoxW(nullptr,L"Не удалось открыть окно приложения.",title,MB_OK|MB_ICONERROR);
    }
    CoUninitialize();
    return result;
}
#endif
