#pragma once
#include "capture.h"
#include "draw.h"

enum class Act {
    None, Record, Pause, Mic, Settings, Extend, Hide, Quit, Cancel, Confirm,
    Output, Input, Select, Play, Save, Folder, Remove, Previous, Next, Back
};
struct Target {
    Act act = Act::None;
    int id = 0;
    Box bounds{};
    wstring tip;
    bool operator==(const Target& t) const { return t.act==act && t.id==id; }
};
enum class Panel { Clips, Settings, Menu, ConfirmExit, ConfirmRemove, Error };
inline wstring durationText(Frame count, bool shortForm=false) {
    wchar_t str[32];
    auto sec = count/audio::rate;
    if (shortForm && sec<3600) swprintf_s(str,L"%02lld:%02lld",sec/60,sec%60);
    else swprintf_s(str,L"%02lld:%02lld:%02lld",sec/3600,sec/60%60,sec%60);
    return str;
}

struct View {
    static constexpr int width=372, pad=8, bar=32, maxRows=5, maxOptions=6;
    static constexpr float recordX=285, micX=319, gearX=352;
    Canvas& c;
    std::array<float,46> peaks{};
    std::vector<ClipPtr> clips;
    ClipPtr playing,saving;
    double progress=0;
    bool busy=false, mic=false;
    RecordingTime::Status time;
    Panel panel = Panel::Clips;
    wstring error, output, input;
    std::vector<Device> outputs, inputs;
    int scroll=0, dropdown=0, firstOption=0, deleting=-1;
    Target hover,focus,pressed;
    std::vector<Target> buttons;
    bool paused() const { return busy && time.state==RecordingTime::Paused; }
    bool warning() const { return busy && time.canExtend(); }
    bool modal() const { return panel==Panel::ConfirmRemove || panel==Panel::ConfirmExit || panel==Panel::Error; }
    explicit View(Canvas& canvas): c(canvas) {}
    void addLevel(float v) {
        std::move(peaks.begin()+1,peaks.end(),peaks.begin());
        peaks.back()=std::clamp(v,0.f,1.f);
    }
    const std::vector<Device>& choices() const { return dropdown==1?outputs:inputs; }
    int rows() const { return std::min(int(clips.size()),maxRows); }
    int optionCount() const { return std::min(int(choices().size()),maxOptions); }
    int panelHeight() const {
        if (panel==Panel::Menu) return 48;
        if (panel==Panel::Settings) return dropdown ? 54+optionCount()*32 : 212;
        if (modal()) return 132;
        if (clips.empty()) return 0;
        return rows()*40 + 6 + (clips.size()>maxRows ? 28 : 0);
    }
    int panelTop() const { return bar+6+(warning()?38:0); }
    int height() const { return (panelHeight()?panelTop()+panelHeight():bar+(warning()?38:0)); }
    Target hit(float x,float y) const {
        for (const auto& t:buttons) if (contains(t.bounds,x,y)) return t;
        return {};
    }
    void add(Act a,Box b,const wstring& tip,int id=0) {
        Target t{a,id,b,tip};
        buttons.push_back(t);
        if (focus==t) c.edge({b.left+1,b.top+1,b.right-1,b.bottom-1},5,ink::blue,1.3f);
    }
    void button(Act a,float x,float y,const wstring& tip,int id=0,unsigned bg=0) {
        Target t{a,id};
        bool over=hover==t, down=pressed==t;
        if (over || down || bg)
            c.rect(box(x-14,y-12,28,24),6,down?0x494F62:(over?ink::hot:bg));
        add(a,box(x-15,y-14,30,28),tip,id);
    }
    void label(Act a,Box b,const wstring& s,unsigned fg,unsigned bg) {
        Target t{a};
        if (pressed==t || hover==t) bg=blend(bg,0xffffff,pressed==t?.16f:.08f);
        c.rect(b,7,bg);
        c.text(s,b,12.5f,fg,true,true);
        add(a,b,L"");
    }
    void cross(float x,float y,unsigned col) {
        c.line(x-4,y-4,x+4,y+4,col);
        c.line(x-4,y+4,x+4,y-4,col);
    }
    void checkmark(float x,float y,unsigned col) {
        c.path({{x-5,y},{x-1.5f,y+3.5f},{x+5,y-4}},col,1.8f);
    }
    void gear(float x,float y,unsigned col) {
        c.ring(x,y,5.65f,col,1.65f);
        c.ring(x,y,2,col,1.45f);
        for (int i=0;i<8;++i) {
            float a=(i+.5f)*.78539816f;
            c.line(x+std::sin(a)*5.9f,y+std::cos(a)*5.9f,x+std::sin(a)*7.3f,y+std::cos(a)*7.3f,col,2.25f);
        }
    }
    void microphone(float x,float y,unsigned col,bool enabled,unsigned bg) {
        c.edge(box(x-2.8f,y-8,5.6f,9.8f),2.8f,col,1.5f);
        c.path({{x-5.8f,y-.8f},{x-5.6f,y+1.2f},{x-4.7f,y+3},{x-3,y+4.5f},{x-1,y+5},
            {x+1,y+5},{x+3,y+4.5f},{x+4.7f,y+3},{x+5.6f,y+1.2f},{x+5.8f,y-.8f}},col);
        c.line(x,y+5,x,y+8,col);
        c.line(x-3,y+8,x+3,y+8,col);
        if (!enabled) {
            c.line(x-7,y-7,x+7,y+7,bg,4);
            c.line(x-7,y-7,x+7,y+7,col,1.65f);
        }
    }
    void triangle(float x,float y,unsigned col) {
        c.path({{x-3,y-5},{x+5,y},{x-3,y+5}},col,1,true);
    }
    void header() {
        using namespace ink;
        c.surface(box(0,0,width,bar));
        for(int j=-1;j<=1;++j) for(int i=0;i<=1;++i) c.dot(11+i*4.f,16+j*4.f,1,0x737C91);
        int count=busy?36:46;
        for(int i=0;i<count;++i) {
            float v=peaks[peaks.size()-count+i];
            float p=float(i)/(count-1);
            float h=v<.00015f ? 2.f : std::min(22.f,2+22*std::pow(v,.52f));
            unsigned col=blend(teal,lilac,p);
            if (v<.00015f) col=blend(col,base,.56f);
            if (paused()) col=blend(col,dim,.52f);
            c.rect(box(26+i*3.5f,16-h*.5f,2.15f,h),1.075f,col);
        }
        c.text(durationText(time.elapsed),box(busy?157.f:191.f,0,72,31),13,
            paused()?amber:(busy?red:text),true,true);
        if (busy) {
            button(Act::Pause,252,16,paused()?L"Продолжить запись":L"Пауза",0,paused()?0x443927:0);
            if (paused()) triangle(252,16,amber);
            else for (float x:{248.f,254.f}) c.rect(box(x,10.5f,3,11),1,pale);
        } else c.rect(box(266,8,1,16),.5f,line);
        button(Act::Record,recordX,16,busy?L"Остановить запись":L"Начать запись");
        if (busy) {
            c.dot(recordX,16,10.25f,red,.16f);
            c.rect(box(recordX-5,11,10,10),2,red);
        } else {
            c.ring(recordX,16,9,red,1.5f);
            c.dot(recordX,16,5.8f,red);
        }
        button(Act::Mic,micX,16,mic?L"Выключить микрофон":L"Включить микрофон",0,mic?0x203F40:0);
        microphone(micX,16,mic?teal:pale,mic,hover.act==Act::Mic?hot:base);
        button(Act::Settings,gearX,16,panel==Panel::Settings?L"Закрыть настройки":L"Настройки и выход",0,
            panel==Panel::Settings?0x35334D:0);
        gear(gearX,16,panel==Panel::Settings?lilac:pale);
        if (warning()) {
            c.surface(box(0,38,width,32),0x2B2621);
            c.dot(16,54,3,amber);
            auto left=durationText(time.limit-time.elapsed+audio::rate-1,true);
            c.text(L"До остановки  "+left,box(28,38,218,32),12.5f,amber,true);
            label(Act::Extend,box(267,42,100,24),L"+120 мин",amber,0x50402C);
        }
        if (modal()) {
            // The clock continues during a warning or confirmation. Always allow
            // stopping both sources or extending the limit in that state.
            buttons.erase(std::remove_if(buttons.begin(),buttons.end(),[&](const Target& t){
                return !busy || t.act==Act::Settings;
            }),buttons.end());
        }
    }
    void field(float y,bool out) {
        using namespace ink;
        auto& list=out?outputs:inputs;
        auto& key=out?output:input;
        auto it=std::find_if(list.begin(),list.end(),[&](const Device& d){return key==d.id;});
        wstring current=it==list.end()?L"Устройство недоступно":it->name;
        Act a=out?Act::Output:Act::Input;
        Box b=box(14,y,width-28,32);
        c.text(out?L"Системный звук":L"Микрофон",box(15,y-24,330,22),12,dim,true);
        c.rect(b,7,ink::field);
        c.edge(b,7,hover.act==a&&!busy?blue:line);
        c.text(current,box(25,y,width-68,32),13,busy?dim:(it==list.end()?red:text));
        c.path({{332,y+14},{337,y+19},{342,y+14}},dim);
        if (!busy) add(a,b,current);
    }
    void menu(float y) {
        using namespace ink;
        label(Act::Hide,box(14,y,166,28),L"Свернуть в трей",text,hot);
        label(Act::Quit,box(192,y,166,28),L"Выйти",0xFFABAF,0x412C36);
    }
    void settings(float top) {
        using namespace ink;
        button(Act::Back,347,top+21,dropdown?L"Назад":L"Закрыть настройки");
        cross(347,top+21,pale);
        if (!dropdown) {
            c.text(L"Настройки",box(15,top+4,110,32),15,text,true);
            if (busy) c.text(L"Смена устройств после записи",box(128,top+4,204,32),11.5f,dim);
            field(top+60,true);
            field(top+121,false);
            menu(top+170);
        } else {
            c.text(dropdown==1?L"Системный звук":L"Микрофон",box(15,top+4,238,32),15,text,true);
            auto& list=choices();
            if (int(list.size())>maxOptions) c.text(L"Прокрутка ↕",box(240,top+4,90,32),12,dim);
            for (int i=0;i<optionCount();++i) {
                int j=firstOption+i;
                auto& item=list[j];
                bool selected=(dropdown==1?output:input)==item.id;
                float y=top+42+32.f*i;
                Box b=box(9,y,width-18,31);
                if (selected || (hover.act==Act::Select && hover.id==j))
                    c.rect(b,6,selected?0x234040:hot);
                c.text(item.name,box(20,y,width-62,31),13,selected?teal:text,selected);
                if (selected) checkmark(340,y+16,teal);
                add(Act::Select,b,item.name,j);
            }
        }
    }
    void track(int idx,float y) {
        using namespace ink;
        auto& item=clips[idx];
        bool saved=!item->path.empty(), active=playing==item;
        auto name=saved?item->suggested():wstring(L"Запись ")+(item->number<10?L"0":L"")+std::to_wstring(item->number);
        if (!busy) {
            Target play{Act::Play,idx};
            if (hover==play) c.rect(box(6,y-14,131,28),6,0x2B3040);
            add(Act::Play,box(6,y-14,131,28),active?L"Остановить прослушивание":
                L"Прослушать · "+(saved?item->path:name),idx);
        }
        c.dot(21,y,10.5f,active?teal:hot);
        if (active) c.rect(box(17.5f,y-3.5f,7,7),1.5f,base);
        else triangle(21,y,busy?0x798098:pale);
        c.text(name,box(40,y-16,96,32),12.5f,text,true);
        auto& env=item->envelope;
        for (int j=0;j<21 && !env.empty();++j) {
            size_t from=env.size()*j/21,to=std::max(from+1,env.size()*(j+1)/21);
            float p=*std::max_element(env.begin()+from,env.begin()+to);
            float h=2+16*std::sqrt(p);
            unsigned col=active && j<21*progress ? teal : (saved?0x619996:0x908CAE);
            c.rect(box(143+j*3.f,y-h*.5f,1.7f,h),.85f,col);
        }
        c.text(durationText(item->length),box(208,y-15,66,30),11.7f,pale,true,true);
        if (!saving) button(Act::Save,291,y,saved?L"Сохранить как…":L"Сохранить WAV",idx);
        unsigned col=saving?dim:saved?pale:teal;
        if (saving==item) c.text(L"…",box(278,y-15,26,30),15,teal,true,true);
        else {
            c.line(291,y-7,291,y+2,col);
            c.path({{287,y-1},{291,y+3},{295,y-1}},col);
            c.path({{284.5f,y+3},{284.5f,y+6},{297.5f,y+6},{297.5f,y+3}},col);
        }
        if (saved) button(Act::Folder,321,y,L"Показать в Проводнике",idx);
        c.path({{314,y+5},{314,y-5.5f},{320,y-5.5f},{322,y-3.5f},{328,y-3.5f},{328,y+5},{314,y+5}},
            saved?teal:0x545B6E);
        if (saving!=item) button(Act::Remove,351,y,L"Убрать из списка",idx);
        cross(351,y,dim);
    }
    void draw(float scale) {
        using namespace ink;
        buttons.clear();
        c.begin(width+pad*2,height()+pad*2,scale);
        c.origin(pad,pad);
        header();
        float top=float(panelTop());
        if (panelHeight()) c.surface(box(0,top,width,float(panelHeight())),ink::panel);
        if (panel==Panel::Settings) settings(top);
        else if (panel==Panel::Menu) menu(top+10);
        else if (modal()) {
            bool fail=panel==Panel::Error, exit=panel==Panel::ConfirmExit;
            c.text(fail?L"Обратите внимание":exit?L"Выйти из приложения?":L"Убрать запись?",
                box(15,top+5,342,30),15,text,true);
            auto s=fail?error:exit?(busy?L"Запись остановится. Все несохранённые дорожки будут удалены.":L"При выходе все несохранённые записи будут удалены."):L"Эта запись ещё не сохранена и будет удалена.";
            auto f=c.format(12.4f);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            c.text(s,box(15,top+34,342,52),12.4f,pale);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (!fail) label(Act::Confirm,box(14,top+90,180,28),exit?L"Выйти без сохранения":L"Удалить",0xFFABAF,0x412C36);
            label(Act::Cancel,box(204,top+90,154,28),fail?L"Понятно":L"Отмена",text,hot);
        } else if (!clips.empty()) {
            for (int i=0;i<rows();++i) {
                float y=top+23+i*40.f;
                if (i) c.rect(box(14,y-20,width-28,1),0,line);
                track(i+scroll,y);
            }
            if (clips.size()>maxRows) {
                float y=top+rows()*40+3;
                c.text(std::to_wstring(1+scroll)+L"–"+std::to_wstring(scroll+rows())+L" из "+std::to_wstring(clips.size()),
                    box(15,y,210,26),12,dim);
                if (scroll) label(Act::Previous,box(266,y,44,24),L"↑",text,hot);
                if (scroll+rows()<int(clips.size())) label(Act::Next,box(314,y,44,24),L"↓",text,hot);
            }
        }
        c.finish();
    }
};
