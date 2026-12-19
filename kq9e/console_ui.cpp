#include "console_ui.hpp"

#include "console_ui_logic.hpp"
#include "i18n_common.hpp"
#include "i18n_console.hpp"
#include "imgui.h"
#include <SDL3/SDL.h>
#include "kq9e_version.h"
#include "ui_theme.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace kq9e::console_ui {
namespace {
constexpr float kPi=3.14159265358979323846f;
constexpr ImU32 gold = IM_COL32(255, 226, 140, 255);
// English keys, translated at draw time (the language can change while the app runs).
constexpr std::array<const char*, 4> name_keys{"PLAY", "ONLINE", "PREFERENCES", "QUIT"};
constexpr std::array<const char*, 4> subtitle_keys{
    "Begin your quest", "Rooms, relays and chat", "Video, audio, controls", "Leave the game"};
LayoutStats g_layout_stats;
InputSource g_input_source=InputSource::Keyboard;
ControllerFamily g_controller_family=ControllerFamily::Generic;
std::array<std::string,kq9e::BtnCount> g_keyboard_keys{};

// Fills the single %s of a translated sentence. The specifier is part of the key, so every
// translation keeps it in whatever position that language needs.
std::string format_one(const char* fmt, std::string_view value) {
    std::string out(fmt ? fmt : "");
    const size_t at = out.find("%s");
    if (at != std::string::npos) out.replace(at, 2, value);
    return out;
}

// `key` names a DS button (also a settings.ini key) and stays English; only the labels shown on the
// pill are translated: the PlayStation face symbols and the PS5 touchpad.
std::string hint_label(const char* key) {
    const int slot = std::strcmp(key,"A")==0 ? kq9e::BtnA :
        std::strcmp(key,"B")==0 ? kq9e::BtnB : std::strcmp(key,"X")==0 ? kq9e::BtnX :
        std::strcmp(key,"Y")==0 ? kq9e::BtnY : std::strcmp(key,"Start")==0 ? kq9e::BtnStart :
        std::strcmp(key,"Select")==0 ? kq9e::BtnSelect : std::strcmp(key,"L")==0 ? kq9e::BtnL :
        std::strcmp(key,"R")==0 ? kq9e::BtnR : -1;
    if(g_input_source!=InputSource::Gamepad && slot>=0 && !g_keyboard_keys[size_t(slot)].empty())
        return g_keyboard_keys[size_t(slot)];
    // button_label() returns literals ("Cross", "A", ...), so .data() is null-terminated.
    if(slot==kq9e::BtnA) return tr(button_label(g_controller_family,ConsoleButton::Confirm).data());
    if(slot==kq9e::BtnB) return tr(button_label(g_controller_family,ConsoleButton::Back).data());
    if(slot==kq9e::BtnX) return tr(button_label(g_controller_family,ConsoleButton::X).data());
    if(slot==kq9e::BtnY) return tr(button_label(g_controller_family,ConsoleButton::Y).data());
    if(slot==kq9e::BtnL) return g_controller_family==ControllerFamily::Xbox?"LB":
        g_controller_family==ControllerFamily::PlayStation?"L1":"L";
    if(slot==kq9e::BtnR) return g_controller_family==ControllerFamily::Xbox?"RB":
        g_controller_family==ControllerFamily::PlayStation?"R1":"R";
#ifdef __PROSPERO__
    if(slot==kq9e::BtnSelect && g_input_source==InputSource::Gamepad &&
       g_controller_family==ControllerFamily::PlayStation) return tr("Touchpad");
#endif
    return key;
}

std::string prefs_hint_label() {
    return g_input_source==InputSource::Gamepad ? hint_label("Start") : "F1";
}

ImU32 rgba(ImVec4 c, float alpha = 1.f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alpha));
}

void text(ImDrawList* dl, ImFont* font, float size, ImVec2 at, ImU32 color, const char* str) {
    dl->AddText(font, size, at, color, str);
}

float text_width(ImFont* font, float size, const char* str) {
    return font ? font->CalcTextSizeA(size, FLT_MAX, 0.f, str).x : 0.f;
}

void check_text(LayoutStats& stats, ImVec2 vp_min, ImVec2 vp_max, ImFont* font, float size, ImVec2 at,
                const char* value) {
    const float width=text_width(font,size,value);
    if(at.x<vp_min.x || at.y<vp_min.y || at.x+width>vp_max.x || at.y+size>vp_max.y) ++stats.text_outside;
    const float sx = vp_min.x + (vp_max.x - vp_min.x) * 0.05f;
    const float sy = vp_min.y + (vp_max.y - vp_min.y) * 0.05f;
    const float ex = vp_max.x - (vp_max.x - vp_min.x) * 0.05f;
    const float ey = vp_max.y - (vp_max.y - vp_min.y) * 0.05f;
    if (at.x < sx || at.y < sy || at.x + width > ex || at.y + size > ey) ++stats.outside_safe;
}

ImVec4 mix_color(ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t);
}

void line_icon(ImDrawList* dl, int item, ImVec2 c, float s, ImU32 color) {
    const float w = 2.2f * s;
    if (item == 0) {
        const ImVec2 outer[]={{c.x-12*s,c.y-22*s},{c.x+24*s,c.y},{c.x-12*s,c.y+22*s}};
        const ImVec2 inner[]={{c.x-7*s,c.y-13*s},{c.x+14*s,c.y},{c.x-7*s,c.y+13*s}};
        dl->AddTriangleFilled(outer[0],outer[1],outer[2],rgba(ImGui::ColorConvertU32ToFloat4(color),.12f));
        dl->AddPolyline(outer,3,color,ImDrawFlags_Closed,w);
        dl->AddTriangleFilled(inner[0],inner[1],inner[2],rgba(ImGui::ColorConvertU32ToFloat4(color),.3f));
    } else if (item == 1) {
        dl->AddCircle(c,24*s,color,40,w);
        dl->AddLine({c.x-24*s,c.y},{c.x+24*s,c.y},color,w);
        dl->PathClear();
        for(int i=0;i<48;++i) {
            const float a=2*kPi*float(i)/48.f;
            dl->PathLineTo({c.x+9*s*std::cos(a),c.y+24*s*std::sin(a)});
        }
        dl->PathStroke(color,ImDrawFlags_Closed,w);
    } else if (item == 2) {
        ImVec2 teeth[32];
        constexpr float tooth_corner_angles[]={-.22f,-.10f,.10f,.22f};
        constexpr float tooth_radii[]={18.f,25.f,25.f,18.f};
        for(int tooth=0;tooth<8;++tooth) {
            for(int corner=0;corner<4;++corner) {
                const float a=-kPi*.5f+tooth*2*kPi/8.f+tooth_corner_angles[corner];
                const float r=tooth_radii[corner]*s;
                teeth[tooth*4+corner]={c.x+r*std::cos(a),c.y+r*std::sin(a)};
            }
        }
        dl->AddPolyline(teeth,32,color,ImDrawFlags_Closed,w);
        dl->AddCircle(c,8*s,color,32,w);
    } else {
        dl->AddRect({c.x+8*s,c.y-24*s},{c.x+25*s,c.y+24*s},color,0.f,0,w);
        dl->AddLine({c.x-24*s,c.y},{c.x+1*s,c.y},color,w);
        dl->AddLine({c.x-8*s,c.y-9*s},{c.x+1*s,c.y},color,w);
        dl->AddLine({c.x+1*s,c.y},{c.x-8*s,c.y+9*s},color,w);
    }
}

ImVec2 centered(ImVec2 p, float width, float height, const char* label, ImFont* font, float size) {
    return ImVec2(p.x + (width - text_width(font,size,label))*.5f, p.y + (height-size)*.5f);
}

void draw_backdrop_impl(ImDrawList* dl, ImVec2 origin, ImVec2 size, float s) {
    const float x=origin.x,y=origin.y,w=size.x,h=size.y;
    dl->AddRectFilledMultiColor({x,y},{x+w,y+h},IM_COL32(35,70,45,255),
                                IM_COL32(16,41,27,255),IM_COL32(16,41,27,255),IM_COL32(35,70,45,255));
    const ImVec2 sweep[]={{x+w*.12f,y},{x+w*.24f,y},{x+w*.57f,y+h},{x+w*.40f,y+h}};
    dl->AddConvexPolyFilled(sweep,4,IM_COL32(231,213,149,10));
    dl->AddRect({x+16*s,y+16*s},{x+w-16*s,y+h-16*s},IM_COL32(214,183,85,95),0,0,1*s);
    const float tick=12*s,inset=16*s;
    for(int c=0;c<4;++c) {
        const float cx=c&1?x+w-inset:x+inset,cy=c&2?y+h-inset:y+inset;
        dl->AddLine({cx,cy},{cx+(c&1?-tick:tick),cy},IM_COL32(225,196,105,135),1.5f*s);
        dl->AddLine({cx,cy},{cx,cy+(c&2?-tick:tick)},IM_COL32(225,196,105,135),1.5f*s);
    }
}
}  // namespace

void draw_backdrop(ImDrawList* dl, ImVec2 origin, ImVec2 size, float scale) {
    draw_backdrop_impl(dl, origin, size, scale);
}

void draw_setup_hints(ImDrawList* dl, ImVec2 origin, ImVec2 size, float s, bool building) {
    ImFont* font=font_body();
    const float key_h=28*s, text_size=15*s, key_size=13*s;
    const std::string confirm=hint_label("A"), back=hint_label("B");
    const std::string left=g_input_source==InputSource::Gamepad?"":g_keyboard_keys[kq9e::BtnLeft];
    const std::string right=g_input_source==InputSource::Gamepad?"":g_keyboard_keys[kq9e::BtnRight];
    const char* captions[3]={tr("Navigate"),
        g_input_source==InputSource::Keyboard?tr("Select"):tr("Confirm"),
        building?tr("Cancel"):tr("Quit")};
    const float nav_width=std::max(30*s,text_width(font,key_size,left.c_str()))+
        std::max(30*s,text_width(font,key_size,right.c_str()))+12*s+
        text_width(font,text_size,captions[0])+24*s;
    const std::string keys[3]={g_input_source==InputSource::Gamepad?confirm:hint_label("A"),
                               confirm,building?back:"Esc"};
    float x=origin.x+(size.x-(nav_width+230*s))*.5f,y=origin.y+size.y-std::max(24*s,size.y*0.05f);
    dl->AddLine({origin.x+size.x*.08f,y-39*s},{origin.x+size.x*.92f,y-39*s},IM_COL32(207,177,78,100),s);
    const auto group=[&](const std::string& key,const char* caption) {
        float w=std::max(34*s,text_width(font,key_size,key.c_str())+12*s);
        dl->AddRectFilled({x,y-key_h},{x+w,y},IM_COL32(49,79,53,255),5*s);
        dl->AddRect({x,y-key_h},{x+w,y},IM_COL32(216,188,99,210),5*s,0,s);
        dl->AddText(font,key_size,{x+(w-text_width(font,key_size,key.c_str()))*.5f,y-key_h+(key_h-key_size)*.5f},gold,key.c_str());
        x+=w+6*s;
        dl->AddText(font,text_size,{x,y-key_h+(key_h-text_size)*.5f},IM_COL32(239,225,185,255),caption);
        x+=text_width(font,text_size,caption)+24*s;
    };
    group(g_input_source==InputSource::Gamepad?"D-pad":tr("Arrows"),captions[0]);
    group(keys[1],captions[1]);
    group(keys[2],captions[2]);
}

Action draw(int& selection, float quit_progress, std::string_view update_notice, std::string_view update_url) {
    g_layout_stats={};
    selection = wrap_selection(selection);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 origin = vp->Pos, size = vp->Size;
    const bool portrait = size.y > size.x;
    const float s = std::max(.25f, std::min(size.x / 1280.f, size.y / 800.f));
    const float x0=origin.x, y0=origin.y, w=size.x, h=size.y;
    draw_backdrop_impl(dl,origin,size,s);

    ImFont* title_font=font_title();
    ImFont* body_font=font_body();
    const ImVec2 vp_max(x0+w,y0+h);
    const float heading_size=22*s, small_size=14*s, label_size=21*s, subtitle_size=14*s;
    const ImVec2 emblem{ x0+106*s, y0+78*s };
    draw_compass_emblem(dl,emblem,46*s);
    const ImVec2 title_at(x0+142*s,y0+65*s);
    check_text(g_layout_stats,origin,vp_max,title_font,heading_size,title_at,"FOUR SWORDS RECOMP");
    text(dl,title_font,heading_size,title_at,IM_COL32(240,215,131,255),"FOUR SWORDS RECOMP");
    const float version_x=x0+w-100*s;
    if (!update_notice.empty()) {
        std::string notice(update_notice);
        const ImVec2 version_at(version_x,y0+56*s);
        const float available = std::max(0.f, version_x - (x0 + 300*s) - 8*s);
        if (portrait)
            notice = format_one(tr("Update: %s"), notice.substr(notice.find_last_of(' ') + 1));
        else if (text_width(body_font, small_size, notice.c_str()) > available)
            notice = format_one(tr("Update: %s"), notice.substr(notice.find_last_of(' ') + 1));
        const ImVec2 notice_at(std::max(x0+300*s,version_x-text_width(body_font,small_size,notice.c_str())-8*s),y0+56*s);
        check_text(g_layout_stats,origin,vp_max,body_font,small_size,notice_at,notice.c_str());
        text(dl,body_font,small_size,notice_at,IM_COL32(240,215,131,255),notice.c_str());
        const ImVec2 notice_size(text_width(body_font,small_size,notice.c_str()),small_size);
        const ImVec2 notice_max(notice_at.x+notice_size.x,notice_at.y+notice_size.y);
        const bool notice_hovered = ImGui::IsMouseHoveringRect(notice_at, notice_max, false);
        if (notice_hovered) dl->AddRect(notice_at, notice_max, IM_COL32(255,235,170,190));
        if (notice_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !update_url.empty())
            SDL_OpenURL(std::string(update_url).c_str());
    }
    const ImVec2 version_at(version_x,y0+56*s);
    check_text(g_layout_stats,origin,vp_max,body_font,small_size,version_at,KQ9E_VERSION_STRING);
    text(dl,body_font,small_size,version_at,IM_COL32(220,198,125,255),KQ9E_VERSION_STRING);
    dl->AddLine(ImVec2(x0+90*s,y0+118*s),ImVec2(x0+w-90*s,y0+118*s),IM_COL32(211,180,85,85),1*s);

    const float gap=(portrait?12.f:22.f)*s, target_card=240*s, row_w=std::min(1064*s,w-64*s);
    const float cw=portrait?row_w:std::max(1.f,std::min(target_card,(row_w-3*gap)/4.f));
    const float ch=portrait?std::min(350*s,(h-500*s-3*gap)/4.f):350*s;
    const float total=portrait?cw:4*cw+3*gap;
    const float left=portrait?x0+32*s:x0+(w-total)*.5f;
    const float top=portrait?y0+145*s:y0+h*.49f-ch*.5f;
    static ImVec4 current=ImVec4(0x38/255.f,0xA8/255.f,0x56/255.f,1.f);
    static float shown_quit_progress=0.f;
    const LinkColour target=kLinkColours[size_t(selection)];
    const ImVec4 dest(target.r/255.f,target.g/255.f,target.b/255.f,1.f);
    const bool deterministic = std::getenv("KQ9E_UI_SHOT") != nullptr;
    if (deterministic) {
        current = dest;
        shown_quit_progress = quit_progress;
    } else {
        const float transition=std::clamp(ImGui::GetIO().DeltaTime/.21f,0.f,1.f);
        current=mix_color(current,dest,transition);
        shown_quit_progress += (quit_progress-shown_quit_progress)*
            std::clamp(ImGui::GetIO().DeltaTime/.18f,0.f,1.f);
    }
    Action action=Action::None;
    const ImVec4 parchmentA=ImVec4(.89f,.82f,.62f,1.f), parchmentB=ImVec4(.75f,.67f,.45f,1.f);
    const ImU32 dark_text=IM_COL32(86,67,37,255);
    const ImVec2 mouse=ImGui::GetIO().MousePos;
    for(int i=0;i<int(Item::Count);++i) {
        const bool selected=i==selection;
        const float card_h=card_height(ch,selected);
        const float cy=portrait?card_y(top,i,ch,gap,selected):top;
        const float cx=portrait?left:left+i*(cw+gap);
        const ImVec2 lo(cx,cy), hi(cx+cw,cy+card_h);
        for(int j=0;j<i;++j) {
            const float prior_h=card_height(ch,j==selection);
            const float prior_y=portrait?card_y(top,j,ch,gap,j==selection):top;
            const float prior_x=portrait?left:left+j*(cw+gap);
            if(cx<prior_x+cw&&cx+cw>prior_x&&cy<prior_y+prior_h&&cy+card_h>prior_y) ++g_layout_stats.overlaps;
        }
        const ImVec2 mouse_delta=ImGui::GetIO().MouseDelta;
        const bool mouse_moved=std::isfinite(mouse_delta.x)&&std::isfinite(mouse_delta.y)&&
                               (std::abs(mouse_delta.x)>.1f||std::abs(mouse_delta.y)>.1f);
        if(g_input_source==InputSource::Mouse&&(mouse_moved||ImGui::IsMouseClicked(ImGuiMouseButton_Left))&&
           mouse.x>=lo.x&&mouse.x<=hi.x&&mouse.y>=lo.y&&mouse.y<=hi.y) {
            selection=i;
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) action=action_for_item(i);
        }
        const ImU32 shadow=IM_COL32(0,0,0,selected?75:45);
        dl->AddRectFilled(ImVec2(lo.x,lo.y+5*s),ImVec2(hi.x,hi.y+5*s),shadow,2*s);
        const ImVec2 card_edge[]={{cx+3*s,cy},{cx+cw-3*s,cy+1*s},{cx+cw,cy+4*s},{cx+cw-1*s,cy+card_h-4*s},
            {cx+cw-5*s,cy+card_h},{cx+4*s,cy+card_h-1*s},{cx,cy+card_h-5*s},{cx+1*s,cy+3*s}};
        if(selected) {
            const ImVec4 deep=ImVec4(current.x*.40f,current.y*.40f,current.z*.40f,1);
            const ImVec4 fill=mix_color(current,deep,.30f);
            const ImVec4 edge=ImVec4(current.x*.34f,current.y*.34f,current.z*.34f,1);
            dl->AddConvexPolyFilled(card_edge,8,rgba(edge));
            dl->AddRectFilledMultiColor(ImVec2(lo.x+2*s,lo.y+2*s),ImVec2(hi.x-2*s,hi.y-2*s),
                rgba(mix_color(fill,ImVec4(1,1,1,1),.10f)),rgba(fill),rgba(deep),rgba(mix_color(fill,deep,.7f)));
            dl->AddRect(ImVec2(lo.x+7*s,lo.y+7*s),ImVec2(hi.x-7*s,hi.y-7*s),
                        rgba(ImVec4(current.x*.40f,current.y*.40f,current.z*.40f,1)),1*s,0,1*s);
            const ImVec2 banner_lo(cx,cy), banner_hi(cx+cw,cy+82*s);
            dl->AddRectFilledMultiColor(banner_lo,banner_hi,rgba(ImVec4(current.x*.53f,current.y*.53f,current.z*.53f,1)),
                rgba(ImVec4(current.x*.46f,current.y*.46f,current.z*.46f,1)),rgba(deep),rgba(deep));
            dl->AddLine(ImVec2(cx,cy+2*s),ImVec2(cx+cw,cy+2*s),gold,2*s);
            dl->AddLine(ImVec2(cx,cy+80*s),ImVec2(cx+cw,cy+80*s),gold,2*s);
            draw_gem(dl,ImVec2(cx+cw*.5f,cy-9*s),12*s,IM_COL32(255,231,153,255));
        } else {
            dl->AddConvexPolyFilled(card_edge,8,rgba(parchmentB));
            dl->AddRectFilledMultiColor(ImVec2(lo.x+1*s,lo.y+1*s),ImVec2(hi.x-1*s,hi.y-1*s),
                                        rgba(parchmentA),rgba(parchmentA),rgba(parchmentB),rgba(parchmentB));
            dl->AddPolyline(card_edge,8,IM_COL32(112,91,51,165),ImDrawFlags_Closed,1*s);
        }
        const ImU32 label=selected?gold:dark_text;
        const char* card_name=tr(name_keys[size_t(i)]);
        const char* card_subtitle=tr(subtitle_keys[size_t(i)]);
        const ImVec2 title_pos=centered(ImVec2(cx,cy+17*s),cw,48*s,card_name,title_font,label_size);
        check_text(g_layout_stats,origin,vp_max,title_font,label_size,title_pos,card_name);
        text(dl,title_font,label_size,title_pos,label,card_name);
        line_icon(dl,i,ImVec2(cx+cw*.5f,cy+card_h*.64f),s,selected?gold:dark_text);
        const float sub_w=text_width(body_font,subtitle_size,card_subtitle);
        const ImVec2 subtitle_at(cx+(cw-sub_w)*.5f,cy+card_h-37*s);
        check_text(g_layout_stats,origin,vp_max,body_font,subtitle_size,subtitle_at,card_subtitle);
        text(dl,body_font,subtitle_size,subtitle_at,
             selected?gold:dark_text,card_subtitle);
        if(selected && i==int(Item::Quit) && shown_quit_progress>0.f) {
            const float radius=43*s;
            dl->PathClear();
            dl->PathArcTo(ImVec2(cx+cw*.5f,cy+card_h*.64f),radius,-kPi*.5f,
                          -kPi*.5f+2*kPi*std::clamp(shown_quit_progress,0.f,1.f),48);
            dl->PathStroke(gold,0,4*s);
        }
    }

    bool touchpad_select = false;
#ifdef __PROSPERO__
    touchpad_select = g_input_source==InputSource::Gamepad&&g_controller_family==ControllerFamily::PlayStation;
#endif
    const std::string chord=format_one(
        tr("In game: R3 Online · Press L2+R2 Switch screen · Hold Start+%s Back here"),
        touchpad_select ? tr("Touchpad") : "Select");
    const float chord_size=15*s, chord_w=text_width(body_font,chord_size,chord.c_str());
    const ImVec2 chord_at(x0+(w-chord_w)*.5f,y0+h-121*s);
    check_text(g_layout_stats,origin,vp_max,body_font,chord_size,chord_at,chord.c_str());
    text(dl,body_font,chord_size,chord_at,IM_COL32(177,166,112,255),chord.c_str());
    dl->AddLine(ImVec2(x0+90*s,y0+h-103*s),ImVec2(x0+w-90*s,y0+h-103*s),IM_COL32(207,177,78,75),1*s);
    const float keyh=28*s,textsize=15*s,keysize=13*s;
    const std::string left_key=g_input_source==InputSource::Gamepad?"":g_keyboard_keys[kq9e::BtnLeft];
    const std::string right_key=g_input_source==InputSource::Gamepad?"":g_keyboard_keys[kq9e::BtnRight];
    const std::string confirm=hint_label("A"),back=hint_label("B");
    const auto kw=[&](const std::string& value){return std::max(30*s,text_width(body_font,keysize,value.c_str())+12*s);};
    const char* captions[]={tr("Navigate"),tr("Select"),tr("Back")};
    const float label_gap=5*s;
    const float group=(kw(left_key)+kw(right_key)+2*label_gap+text_width(body_font,textsize,captions[0])+28*s)+
        (kw(confirm)+label_gap+text_width(body_font,textsize,captions[1])+28*s)+
        (kw(back)+label_gap+text_width(body_font,textsize,captions[2]));
    float fx=x0+(w-group)*.5f, fy=y0+h-68*s;
    const auto key=[&](const std::string& label,int arrow=0) {
        const float keyw=kw(label); const ImVec2 lo(fx,fy-keyh),hi(fx+keyw,fy);
        dl->AddRectFilled(lo,hi,IM_COL32(49,79,53,255),5*s);
        dl->AddRect(lo,hi,IM_COL32(216,188,99,210),5*s,0,1*s);
        if(arrow&&g_input_source==InputSource::Gamepad) {
            const float cy=fy-keyh*.5f,cx=fx+keyw*.5f,d=float(arrow);
            const ImVec2 tail(cx-5*s*d,cy),head(cx+5*s*d,cy);
            dl->AddLine(tail,head,gold,1.8f*s);
            dl->AddLine(head,{head.x-5*s*d,head.y-4*s},gold,1.8f*s);
            dl->AddLine(head,{head.x-5*s*d,head.y+4*s},gold,1.8f*s);
        } else {
            const ImVec2 at=centered(lo,keyw,keyh,label.c_str(),body_font,keysize);
            text(dl,body_font,keysize,at,gold,label.c_str());
            check_text(g_layout_stats,origin,vp_max,body_font,keysize,at,label.c_str());
        }
        fx+=keyw+label_gap;
    };
    const auto caption=[&](const char* value) {
        const ImVec2 at(fx,fy-keyh+(keyh-textsize)*.5f);
        text(dl,body_font,textsize,at,IM_COL32(239,225,185,255),value);
        check_text(g_layout_stats,origin,vp_max,body_font,textsize,at,value);
        fx+=text_width(body_font,textsize,value)+28*s;
    };
    key(left_key,-1);key(right_key,1);caption(captions[0]);
    key(confirm);caption(captions[1]);
    key(back);
    const ImVec2 back_at(fx,fy-keyh+(keyh-textsize)*.5f);
    text(dl,body_font,textsize,back_at,IM_COL32(239,225,185,255),captions[2]);
    check_text(g_layout_stats,origin,vp_max,body_font,textsize,back_at,captions[2]);
    return action;
}

LayoutStats last_layout_stats() { return g_layout_stats; }

float widget_font_scale(float layout_scale) {
    const float ui = kq9e::ui_scale();
    return layout_scale / (ui > 0.01f ? ui : 1.f);
}
float widget_line_height(float layout_scale) {
    ImFont* f = font_body();
    ImGuiIO& io = ImGui::GetIO();
    return io.FontGlobalScale * f->FontSize * f->Scale * widget_font_scale(layout_scale);
}

PrefEvents draw_preferences(PrefScreenState& state, const PrefInput& in,
                           const std::vector<PrefRow>& rows,
                           std::string_view update_notice, std::string_view update_url,
                           float bottom_inset) {
    PrefEvents events;
    events.back=in.back;
    state.tab=step_prefs_tab(state.tab,in.tab_delta);
    state.selection=step_prefs_selection(state.selection,in.move,int(rows.size()));
    if(in.confirm && !rows.empty()) events.activate_row=state.selection;
    if(in.adjust && !rows.empty() && (rows[size_t(state.selection)].type==PrefRowType::Slider ||
       rows[size_t(state.selection)].type==PrefRowType::Choice ||
       rows[size_t(state.selection)].type==PrefRowType::Toggle)) {
        events.adjust_row=state.selection; events.adjust_delta=in.adjust;
    }
    g_layout_stats={};
    const ImGuiViewport* vp=ImGui::GetMainViewport();
    const ImVec2 o=vp->Pos,z=vp->Size;
    const bool portrait=z.y>z.x;
    const float s=std::max(.25f,portrait?z.x/1280.f:std::min(z.x/1280.f,z.y/800.f));
    ImDrawList* dl=ImGui::GetBackgroundDrawList();
    ImFont* title=font_title(); ImFont* body=font_body();
    const ImU32 dark=IM_COL32(76,58,34,255), parchment=IM_COL32(226,208,166,255);
    draw_backdrop(dl,o,z,s);
    draw_compass_emblem(dl,{o.x+75*s,o.y+74*s},42*s);
    const char* heading=tr("PREFERENCES");
    text(dl,title,25*s,{o.x+119*s,o.y+58*s},IM_COL32(240,215,131,255),heading);
    check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},title,25*s,{o.x+119*s,o.y+58*s},heading);
    const float version_x=o.x+z.x-100*s;
    text(dl,body,14*s,{version_x,o.y+57*s},IM_COL32(220,198,125,255),KQ9E_VERSION_STRING);
    check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,14*s,{version_x,o.y+57*s},KQ9E_VERSION_STRING);
    if(!update_notice.empty()) {
        const std::string notice(update_notice);
        const float nw=text_width(body,14*s,notice.c_str());
        const ImVec2 at(std::max(o.x+330*s,version_x-nw-8*s),o.y+57*s);
        text(dl,body,14*s,at,IM_COL32(240,215,131,255),notice.c_str());
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,14*s,at,notice.c_str());
        const ImVec2 hi(at.x+nw,at.y+14*s);
        if(ImGui::IsMouseHoveringRect(at,hi,false)) {
            dl->AddRect(at,hi,IM_COL32(255,235,170,190));
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)&&!update_url.empty())
                SDL_OpenURL(std::string(update_url).c_str());
        }
    }
    const char* tabs[]={tr("VIDEO"),tr("AUDIO"),tr("CONTROLS"),tr("GENERAL")};
    const float tab_y=o.y+112*s, tab_h=38*s, gap=10*s;
    const float tab_ws[]={132*s,132*s,170*s,150*s};
    float total=0; for(float w:tab_ws) total+=w; total+=3*gap;
    float tx=o.x+(z.x-total)*.5f;
    const ImVec2 mouse=ImGui::GetIO().MousePos;
    for(int i=0;i<4;++i) {
        const ImVec2 lo(tx,tab_y),hi(tx+tab_ws[i],tab_y+tab_h);
        const bool selected=state.tab==i;
        dl->AddRectFilled(lo,hi,selected?IM_COL32(117,133,78,255):IM_COL32(226,208,166,255),6*s);
        dl->AddRect(lo,hi,IM_COL32(216,188,99,210),6*s,0,1*s);
        const ImVec2 at=centered(lo,tab_ws[i],tab_h,tabs[i],title,15*s);
        text(dl,title,15*s,at,selected?IM_COL32(255,232,165,255):dark,tabs[i]);
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},title,15*s,at,tabs[i]);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)&&mouse.x>=lo.x&&mouse.x<=hi.x&&mouse.y>=lo.y&&mouse.y<=hi.y) state.tab=i;
        tx+=tab_ws[i]+gap;
    }
    const float px=o.x+48*s, py=o.y+170*s, pw=z.x-96*s, ph=z.y-286*s-bottom_inset;
    const ImVec2 plo(px,py),phi(px+pw,py+ph);
    dl->AddRectFilled(plo,phi,parchment,8*s);
    dl->AddRect(plo,phi,IM_COL32(173,145,88,210),8*s,0,1.5f*s);
    const int visible=std::max(1,int(std::floor((ph-70*s)/(66*s))));
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.f && !rows.empty() &&
        mouse.x >= plo.x && mouse.x <= phi.x && mouse.y >= plo.y && mouse.y <= phi.y) {
        const int steps = std::max(1, int(std::abs(wheel)));
        const int delta = wheel > 0.f ? -steps : steps;
        state.selection = step_prefs_selection(state.selection, delta, int(rows.size()));
        g_input_source = InputSource::Mouse;
    }
    state.scroll=prefs_scroll(state.scroll,state.selection,int(rows.size()),visible);
    const int row_end=std::min(int(rows.size()),state.scroll+visible);
    const float row_h=std::min(66*s,std::max(44*s,(ph-70*s)/float(std::max(1,row_end-state.scroll))));
    const float row_x=px+22*s,row_w=pw-44*s;
    const ImVec2 md=ImGui::GetIO().MouseDelta;
    const bool moved=std::abs(md.x)>.1f||std::abs(md.y)>.1f;
    std::vector<ImVec4> row_bounds;
    if(rows.empty()) text(dl,body,18*s,{px+34*s,py+35*s},dark,tr("No settings"));
    for(int i=state.scroll;i<row_end;++i) {
        const float ry=py+18*s+float(i-state.scroll)*row_h;
        const ImVec2 lo(row_x,ry),hi(row_x+row_w,ry+row_h-5*s);
        for (const ImVec4& prior : row_bounds)
            if (lo.x < prior.z && hi.x > prior.x && lo.y < prior.w && hi.y > prior.y)
                ++g_layout_stats.overlaps;
        row_bounds.emplace_back(lo.x,lo.y,hi.x,hi.y);
        const bool selected=int(i)==state.selection;
        if(selected) dl->AddRectFilled(lo,hi,IM_COL32(117,133,78,255),5*s);
        else if(i%2==0) dl->AddRectFilled(lo,hi,IM_COL32(239,227,195,150),5*s);
        if(g_input_source==InputSource::Mouse&&moved&&mouse.x>=lo.x&&mouse.x<=hi.x&&mouse.y>=lo.y&&mouse.y<=hi.y)
            state.selection=int(i);
        const ImU32 fg=selected?IM_COL32(255,232,165,255):dark;
        const PrefRow& r=rows[i];
        const ImVec2 label_at(row_x+16*s,ry+(row_h-20*s)*.5f);
        text(dl,body,17*s,label_at,fg,r.label.c_str());
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,17*s,label_at,r.label.c_str());
        const float valw=text_width(body,16*s,r.value.c_str());
        const float vx=row_x+row_w-20*s-valw;
        const float avail_h=hi.y-lo.y;
        if(r.type==PrefRowType::Slider) {
            const float bw=std::max(110*s,row_w*.30f), bh=10*s, bx=row_x+row_w-bw-90*s, by=lo.y+avail_h*.5f;
            dl->AddRectFilled({bx,by-bh*.5f},{bx+bw,by+bh*.5f},IM_COL32(245,235,207,230),bh*.5f);
            dl->AddRect({bx,by-bh*.5f},{bx+bw,by+bh*.5f},IM_COL32(86,67,37,180),bh*.5f,0,1*s);
            const float fillw=bw*std::clamp(r.percent,0,100)/100.f;
            dl->AddRectFilled({bx,by-bh*.5f},{bx+fillw,by+bh*.5f},IM_COL32(201,165,88,255),bh*.5f);
            const std::string percent=std::to_string(std::clamp(r.percent,0,100))+"%";
            const ImU32 pct_col=selected?IM_COL32(255,232,165,255):IM_COL32(86,67,37,255);
            text(dl,body,15*s,{bx+bw+10*s,ry+(row_h-18*s)*.5f},pct_col,percent.c_str());
            check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,15*s,
                       {bx+bw+10*s,ry+(row_h-18*s)*.5f},percent.c_str());
        } else if(r.type==PrefRowType::Text || r.type==PrefRowType::Choice) {
            const float boxh=30*s;
            const float boxw=std::max(130*s,valw+24*s);
            const float boxr=vx+valw+10*s;
            const float boxl=boxr-boxw;
            const float boxt=lo.y+(avail_h-boxh)*.5f;
            const float boxb=boxt+boxh;
            dl->AddRectFilled({boxl,boxt},{boxr,boxb},IM_COL32(245,235,207,255),4*s);
            dl->AddRect({boxl,boxt},{boxr,boxb},IM_COL32(173,145,88,210),4*s,0,1*s);
            if(selected) dl->AddRect({boxl-2*s,boxt-2*s},{boxr+2*s,boxb+2*s},IM_COL32(216,188,99,255),5*s,0,1.5f*s);
            text(dl,body,16*s,{vx,ry+(row_h-18*s)*.5f},IM_COL32(86,67,37,255),r.value.c_str());
            check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,16*s,
                       {vx,ry+(row_h-18*s)*.5f},r.value.c_str());
        } else if(r.type==PrefRowType::Toggle) {
            const float boxh=30*s;
            const float boxw=valw+28*s;
            const float boxl=vx-14*s;
            const float boxr=boxl+boxw;
            const float boxt=lo.y+(avail_h-boxh)*.5f;
            const float boxb=boxt+boxh;
            const float rad=std::min(8*s,boxh*.35f);
            dl->AddRectFilled({boxl,boxt},{boxr,boxb},IM_COL32(201,176,113,255),rad);
            dl->AddRect({boxl,boxt},{boxr,boxb},IM_COL32(86,67,37,150),rad,0,1*s);
            text(dl,body,16*s,{boxl+(boxw-valw)*.5f,ry+(row_h-18*s)*.5f},IM_COL32(86,67,37,255),r.value.c_str());
            check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,16*s,
                       {boxl+(boxw-valw)*.5f,ry+(row_h-18*s)*.5f},r.value.c_str());
        } else {
            text(dl,body,16*s,{vx,ry+(row_h-18*s)*.5f},fg,r.value.c_str());
            check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,16*s,
                       {vx,ry+(row_h-18*s)*.5f},r.value.c_str());
        }
        if(g_input_source==InputSource::Mouse&&ImGui::IsMouseClicked(ImGuiMouseButton_Left)&&mouse.x>=lo.x&&mouse.x<=hi.x&&mouse.y>=lo.y&&mouse.y<=hi.y) {
            events.activate_row=int(i);
            if(r.type==PrefRowType::Slider) { events.adjust_row=int(i); events.adjust_delta=mouse.x<(lo.x+hi.x)*.5f?-1:1; }
        }
        if(selected) dl->AddLine({row_x,ry+row_h-2*s},{row_x+row_w,ry+row_h-2*s},IM_COL32(173,145,88,100),1*s);
    }
    if(int(rows.size())>visible) {
        const std::string indicator=std::to_string(state.scroll+1)+"/"+std::to_string(rows.size());
        const ImVec2 at(px+pw-58*s,py+ph-39*s);
        text(dl,body,12*s,at,IM_COL32(108,91,57,220),indicator.c_str());
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,12*s,at,indicator.c_str());
    }
    const size_t selected_index=rows.empty()?0:size_t(std::clamp(state.selection,0,int(rows.size())-1));
    if(!rows.empty()&&!rows[selected_index].help.empty())
        text(dl,body,14*s,{px+28*s,py+ph-39*s},IM_COL32(108,91,57,255),rows[selected_index].help.c_str());
    if(!rows.empty()&&!rows[selected_index].help.empty())
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,14*s,
                   {px+28*s,py+ph-39*s},rows[selected_index].help.c_str());
    // Compact device-labelled footer hints.
    const std::string tab_l=hint_label("L"),tab_r=hint_label("R"),a=hint_label("A"),b=hint_label("B");
    const char* captions[]={tr("Tabs"),tr("Navigate"),tr("Change"),tr("Back")};
    const std::string keys[]={tab_l+"/"+tab_r,g_input_source==InputSource::Gamepad?"":g_keyboard_keys[kq9e::BtnUp]+"/"+g_keyboard_keys[kq9e::BtnDown],a,b};
    float fx=o.x+std::max(45*s,z.x*0.05f), fy=o.y+z.y-43*s;
    for(int i=0;i<4;++i) {
        const float kw=std::max(34*s,text_width(body,13*s,keys[i].c_str())+12*s);
        dl->AddRectFilled({fx,fy-26*s},{fx+kw,fy},IM_COL32(49,79,53,255),4*s);
        dl->AddRect({fx,fy-26*s},{fx+kw,fy},IM_COL32(216,188,99,220),4*s,0,1*s);
        if(i==1&&g_input_source==InputSource::Gamepad) {
            const float cx=fx+kw*.5f, cy=fy-13*s;
            dl->AddTriangleFilled({cx-4.5f*s,cy-2.5f*s},{cx,cy-8*s},{cx+4.5f*s,cy-2.5f*s},IM_COL32(240,215,131,255));
            dl->AddTriangleFilled({cx-4.5f*s,cy+2.5f*s},{cx,cy+8*s},{cx+4.5f*s,cy+2.5f*s},IM_COL32(240,215,131,255));
        } else {
            text(dl,body,13*s,{fx+6*s,fy-21*s},IM_COL32(240,215,131,255),keys[i].c_str());
            check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,13*s,{fx+6*s,fy-21*s},keys[i].c_str());
        }
        fx+=kw+7*s; text(dl,body,14*s,{fx,fy-21*s},IM_COL32(239,225,185,255),captions[i]);
        check_text(g_layout_stats,o,{o.x+z.x,o.y+z.y},body,14*s,{fx,fy-21*s},captions[i]);
        fx+=text_width(body,14*s,captions[i])+24*s;
    }
    return events;
}

void set_input_hints(InputSource source, ControllerFamily family,
                     const std::array<std::string,kq9e::BtnCount>& keyboard_keys) {
    g_input_source=source;
    g_controller_family=family;
    g_keyboard_keys=keyboard_keys;
}

std::string screen_swap_hint(std::string_view keyboard_binding) {
    if (g_input_source != InputSource::Gamepad)
        return std::string(keyboard_binding);
    switch (g_controller_family) {
    case ControllerFamily::PlayStation: return "L2+R2";
    case ControllerFamily::Xbox: return "LT+RT";
    case ControllerFamily::Nintendo: return "ZL+ZR";
    default: return "L2+R2";
    }
}

bool quit_card_mouse_down(int selection) {
    if(selection!=int(Item::Quit)||!ImGui::IsMouseDown(ImGuiMouseButton_Left)) return false;
    const ImGuiViewport* vp=ImGui::GetMainViewport();
    const ImVec2 o=vp->Pos,z=vp->Size;
    const bool portrait=z.y>z.x;
    const float s=std::max(.25f,std::min(z.x/1280.f,z.y/800.f));
    const float gap=(portrait?12.f:22.f)*s,row_w=std::min(1064*s,z.x-64*s);
    const float cw=portrait?row_w:std::max(1.f,std::min(240*s,(row_w-3*gap)/4.f));
    const float ch=portrait?std::min(350*s,(z.y-500*s-3*gap)/4.f):350*s;
    const float total=portrait?cw:4*cw+3*gap;
    const float left=portrait?o.x+32*s:o.x+(z.x-total)*.5f;
    const float top=portrait?o.y+145*s:o.y+z.y*.49f-ch*.5f;
    const float x=portrait?left:left+3*(cw+gap), y=portrait?card_y(top,3,ch,gap,false):top;
    const ImVec2 m=ImGui::GetIO().MousePos;
    return m.x>=x&&m.x<=x+cw&&m.y>=y&&m.y<=y+ch;
}

LayoutStats draw_online_room(const OnlineSnapshot& snapshot, OnlineDialogState& state, std::string_view, float bottom_inset) {
    LayoutStats stats{};
    std::vector<std::pair<ImVec2,ImVec2>> panels;
    const ImGuiViewport* viewport=ImGui::GetMainViewport();
    const ImVec2 origin=viewport->Pos,vp=viewport->Size;
    const bool portrait=vp.y>vp.x;
    const float s=std::max(.25f,portrait?vp.x/1280.f:std::min(vp.x/1280.f,vp.y/800.f));
    ImDrawList* dl=ImGui::GetBackgroundDrawList();
    draw_backdrop(dl,origin,vp,s);
    draw_compass_emblem(dl,{origin.x+75*s,origin.y+74*s},42*s);
    dl->AddText(font_title(),22*s,{origin.x+125*s,origin.y+58*s},IM_COL32(240,215,131,255),tr("ONLINE PLAY"));
    dl->AddText(font_body(),14*s,{origin.x+vp.x-90*s,origin.y+55*s},IM_COL32(220,198,125,255),KQ9E_VERSION_STRING);
    ImGui::SetNextWindowPos({origin.x+36*s,origin.y+112*s},ImGuiCond_Always);
    ImGui::SetNextWindowSize({vp.x-72*s,vp.y-bottom_inset-origin.y-112*s-16*s},ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,IM_COL32(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg,IM_COL32(226,208,166,255));
    ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(76,58,34,255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{8*s,8*s});
    const ImVec2 item_spacing=ImGui::GetStyle().ItemSpacing;
    const ImVec2 frame_padding=ImGui::GetStyle().FramePadding;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{item_spacing.x*s,item_spacing.y*s});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{frame_padding.x*s,frame_padding.y*s});
    ImGui::Begin("##console-room",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(widget_font_scale(s));
    ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(239,225,185,255));
    const std::string host_tag=snapshot.is_host?std::string(tr("Host"))+"  ·  ":std::string();
    ImGui::Text("%s    %s%s",snapshot.room_name.c_str(),host_tag.c_str(),
                snapshot.group_started?tr("In game"):tr("Waiting for players"));
    ImGui::Separator(); const float half=(ImGui::GetContentRegionAvail().x-10*s)/2;
    const float panel_h=std::max(150*s,ImGui::GetContentRegionAvail().y-76*s);
    ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(76,58,34,255));
    ImGui::BeginChild("##seats",portrait?ImVec2(0,panel_h):ImVec2(half,panel_h),true);
    { const ImVec2 p=ImGui::GetWindowPos(), z=ImGui::GetWindowSize(); panels.push_back({p,{p.x+z.x,p.y+z.y}}); }
    ImGui::PushStyleColor(ImGuiCol_ChildBg,IM_COL32(214,195,148,255));
    ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(76,58,34,255));
    { const ImVec2 p=ImGui::GetCursorScreenPos(); const float lh=ImGui::GetTextLineHeight();
      const float barh=lh+8*s;
      ImGui::GetWindowDrawList()->AddRectFilled({p.x,p.y},{p.x+ImGui::GetContentRegionAvail().x,p.y+barh},IM_COL32(201,176,113,150));
      ImGui::GetWindowDrawList()->AddText(font_body(),ImGui::GetFontSize(),
          ImVec2(p.x+8*s,p.y+(barh-lh)*.5f),IM_COL32(140,102,30,255),tr("SEATS"));
      ImGui::Dummy(ImVec2(0,barh)); }
    ImGui::Separator();
    int seat_row=0;
    for(const auto& seat:snapshot.seats) {
        if(seat_row++%2==0) {
            const ImVec2 p=ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled({p.x,p.y},{p.x+ImGui::GetContentRegionAvail().x,
                p.y+ImGui::GetTextLineHeightWithSpacing()},IM_COL32(239,227,195,110));
        }
        const auto c=kLinkColours[size_t(std::clamp(seat.seat,0,3))];
        const ImVec2 gem_at=ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(18*s,ImGui::GetTextLineHeight()));
        draw_gem(ImGui::GetWindowDrawList(),ImVec2(gem_at.x+9*s,gem_at.y+ImGui::GetTextLineHeight()*.5f),
                 7*s,IM_COL32(c.r,c.g,c.b,255));
        ImGui::SameLine();
        const std::string ping=seat.ping_ms<0?"—":std::to_string(seat.ping_ms)+" ms";
        const std::string you=seat.is_you?" ("+std::string(tr("You"))+")":std::string();
        const std::string host_mark=seat.host?" ["+std::string(tr("Host"))+"]":std::string();
        ImGui::Text("%s%s%s  ·  %s  ·  %s",seat.name.c_str(),you.c_str(),host_mark.c_str(),ping.c_str(),
                    seat.link==2?tr("direct"):tr("relay"));
    }
    ImGui::PopStyleColor(2); ImGui::EndChild(); ImGui::PopStyleColor(); if(portrait) ImGui::Spacing(); else ImGui::SameLine();
    ImGui::BeginChild("##chat",portrait?ImVec2(0,panel_h):ImVec2(half,panel_h),true);
    { const ImVec2 p=ImGui::GetWindowPos(), z=ImGui::GetWindowSize(); panels.push_back({p,{p.x+z.x,p.y+z.y}}); }
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetWindowPos(),
        {ImGui::GetWindowPos().x+ImGui::GetWindowSize().x,ImGui::GetWindowPos().y+ImGui::GetWindowSize().y},
        IM_COL32(173,145,88,170),4*s,0,1*s);
    { const ImVec2 p=ImGui::GetCursorScreenPos(); const float lh=ImGui::GetTextLineHeight();
      const float barh=lh+8*s;
      ImGui::GetWindowDrawList()->AddRectFilled({p.x,p.y},{p.x+ImGui::GetContentRegionAvail().x,p.y+barh},IM_COL32(201,176,113,150));
      ImGui::GetWindowDrawList()->AddText(font_body(),ImGui::GetFontSize(),
          ImVec2(p.x+8*s,p.y+(barh-lh)*.5f),IM_COL32(140,102,30,255),tr("CHAT"));
      ImGui::Dummy(ImVec2(0,barh)); }
    ImGui::Separator();
    ImGui::BeginChild("##chat-lines",ImVec2(0,-ImGui::GetFrameHeightWithSpacing()-4*s),false);
    std::array<std::string,4> seat_names{};
    for(const auto& seat:snapshot.seats)
        seat_names[size_t(std::clamp(seat.seat,0,3))]=seat.name;
    ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(76,58,34,255));
    for(const auto& line:snapshot.chat) {
        ImGui::PushTextWrapPos();
        if(line.system) {
            ImGui::TextColored(ImVec4(.48f,.44f,.35f,1),"%s",line.text.c_str());
        } else {
            const LinkColour c=chat_speaker_colour(line.who,seat_names);
            if (!line.who.empty()) {
                ImGui::TextColored(ImVec4(c.r/255.f,c.g/255.f,c.b/255.f,1),"%s:",line.who.c_str());
                ImGui::SameLine(0,0);
                ImGui::TextUnformatted((" "+line.text).c_str());
            } else ImGui::TextUnformatted(line.text.c_str());
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::PopStyleColor();
    if(state.chat_scroll==0) ImGui::SetScrollHereY(1.f);
    else ImGui::SetScrollY(std::max(0.f,ImGui::GetScrollMaxY()-state.chat_scroll*ImGui::GetTextLineHeightWithSpacing()));
    ImGui::EndChild();
    ImGui::PushStyleColor(ImGuiCol_FrameBg,IM_COL32(238,224,186,255)); ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(76,58,34,255));
    ImGui::PushStyleColor(ImGuiCol_Border,IM_COL32(186,145,55,255)); ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,state.chat_editing?2*s:1*s);
    ImGui::SetNextItemWidth(-1); state.field_active=state.chat_editing;
    if(state.chat_editing) {
        ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##chat-input","",state.chat.data(),state.chat.size());
    } else {
        const ImVec2 field_size(-1, ImGui::GetFrameHeight());
        if(ImGui::InvisibleButton("##chat-prompt",field_size)) state.chat_editing=true;
        const ImVec2 min=ImGui::GetItemRectMin(), max=ImGui::GetItemRectMax();
        ImDrawList* draw=ImGui::GetWindowDrawList();
        draw->AddRectFilled(min,max,IM_COL32(238,224,186,255),4*s);
        draw->AddRect(min,max,IM_COL32(186,145,55,255),4*s,0,1*s);
        const std::string prompt=format_one(tr("Press %s to chat"),hint_label("X"));
        draw->AddText(ImVec2(min.x+10*s,min.y+(max.y-min.y-ImGui::GetTextLineHeight())*.5f),
                      IM_COL32(76,58,34,255),prompt.c_str());
    }
    ImGui::PopStyleVar(); ImGui::PopStyleColor(3); ImGui::EndChild(); ImGui::PopStyleColor();
    ImGui::Separator(); ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(194,181,139,255));
    ImGui::TextDisabled("%s",tr("In game: use the game's multiplayer menu to create or join a group."));
    ImGui::PopStyleColor();
    // key: the DS button (English, also a settings.ini key); label: the English caption key.
    struct RoomHint { const char* key; const char* label; };
    const RoomHint hints[]={{"A","Launch game"},{"X","Chat"},{"Y","Leave room"},{"B","Home"},{"Prefs","Prefs"}};
    std::array<const char*,5> captions{};
    const float hint_h=30*s,key_size=15*s,label_size=17*s,gap=6*s,group_gap=22*s;
    float total_w=0.f;
    std::array<float,5> pill_widths{},label_widths{};
    std::array<std::string,5> labels{};
    for(size_t i=0;i<std::size(hints);++i) {
        labels[i]=std::strcmp(hints[i].key,"Prefs")==0 ? prefs_hint_label() : hint_label(hints[i].key);
        captions[i]=tr(hints[i].label);
        const ImVec2 measured=font_body()->CalcTextSizeA(key_size,FLT_MAX,0.f,labels[i].c_str());
        pill_widths[i]=std::max(28.f*s,measured.x+12*s);
        label_widths[i]=text_width(font_body(),label_size,captions[i]);
        total_w+=pill_widths[i]+gap+label_widths[i]+(i+1<std::size(hints)?group_gap:0.f);
    }
    const ImVec2 footer_at=ImGui::GetCursorScreenPos();
    const float footer_w=ImGui::GetContentRegionAvail().x;
    float hint_x=footer_at.x+std::max(0.f,(footer_w-total_w)*.5f);
    for(size_t i=0;i<std::size(hints);++i) {
        const ImVec2 at(hint_x,footer_at.y);
        const ImVec2 pill(pill_widths[i],hint_h);
        dl->AddRectFilled(at,{at.x+pill.x,at.y+pill.y},IM_COL32(49,79,53,255),4.f*s);
        dl->AddRect(at,{at.x+pill.x,at.y+pill.y},IM_COL32(216,188,99,220),4.f*s,0,1.f*s);
        const ImVec2 key_size_px=font_body()->CalcTextSizeA(key_size,FLT_MAX,0.f,labels[i].c_str());
        dl->AddText(font_body(),key_size,
                    {at.x+(pill.x-key_size_px.x)*.5f,at.y+(pill.y-key_size_px.y)*.5f},
                    IM_COL32(240,215,131,255),labels[i].c_str());
        dl->AddText(font_body(),label_size,
                    {at.x+pill.x+gap,at.y+(pill.y-label_size)*.5f},
                    IM_COL32(239,225,185,255),captions[i]);
        hint_x+=pill.x+gap+label_widths[i]+group_gap;
    }
    ImGui::Dummy(ImVec2(footer_w,hint_h));
    ImGui::End(); ImGui::PopStyleVar(3); ImGui::PopStyleColor(3);
    for(size_t i=0;i<panels.size();++i) {
        const auto& a=panels[i];
        if(a.first.x<0||a.first.y<0||a.second.x>vp.x||a.second.y>vp.y) ++stats.text_outside;
        for(size_t j=i+1;j<panels.size();++j) {
            const auto& b=panels[j];
            if(a.first.x<b.second.x&&a.second.x>b.first.x&&a.first.y<b.second.y&&a.second.y>b.first.y) ++stats.overlaps;
        }
    }
    return stats;
}

LayoutStats draw_online_dialog(const OnlineSnapshot& snapshot, OnlineDialogState& state, float bottom_inset) {
    LayoutStats stats{};
    state.field_active=false;
    const ImVec2 viewport = ImGui::GetIO().DisplaySize;
    const float scale = std::max(.25f, std::min(viewport.x / 1280.f, viewport.y / 800.f));
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0,0), viewport, IM_COL32(0,0,0,155));
    const float width = std::min(660.f * scale, viewport.x - 40.f * scale);
    const int relay_rows = std::clamp(std::max(4, int(snapshot.relays.size())), 4, 8);
    const float relay_list_h = 34.f * scale * float(relay_rows);
    const float line_h = widget_line_height(scale);
    const float spacing_y = ImGui::GetStyle().ItemSpacing.y;
    const float frame_h = line_h + ImGui::GetStyle().FramePadding.y * 2.f;
    const float separator_h = 1.f * scale + 2.f * spacing_y;
    const float footer_h = 24.f * scale + spacing_y;
    const float error_h = state.error.empty() ? 0.f : line_h + spacing_y;
    const float header_h = line_h + separator_h;
    float content_h = header_h + error_h;
    if (state.dialog == OnlineDialog::Relays)
        content_h += std::min(relay_list_h, 34.f * scale * 8.f) + spacing_y + footer_h;
    else if (state.dialog == OnlineDialog::RelayForm)
        content_h += 3.f * (line_h + spacing_y + frame_h + spacing_y) +
                     line_h + separator_h + footer_h;
    else if (state.dialog == OnlineDialog::CreateRoom)
        content_h += 2.f * (line_h + spacing_y + frame_h + spacing_y) +
                     separator_h + footer_h;
    else if (state.dialog == OnlineDialog::Password)
        content_h += line_h + spacing_y + frame_h + separator_h + footer_h;
    else
        content_h += line_h + separator_h + footer_h;
    const float height = std::min(content_h + 48.f * scale, viewport.y - 40.f * scale);
    ImGui::SetNextWindowPos(ImVec2(viewport.x*.5f, (viewport.y-bottom_inset)*.5f), ImGuiCond_Always, ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize(ImVec2(width,height), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(205,187,137,255));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(216,188,99,255));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(76,58,34,255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 9.f*scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.f*scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.f*scale,20.f*scale));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(238,224,186,255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(246,235,207,255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(250,239,211,255));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, IM_COL32(56,168,86,155));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(186,145,55,255));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(226,208,166,255));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f*scale);
    ImGui::Begin("##console-online-dialog", nullptr, ImGuiWindowFlags_NoDecoration|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoResize);
    ImGui::SetWindowFontScale(widget_font_scale(scale));
    const ImVec2 panel_min=ImGui::GetWindowPos(), panel_max(panel_min.x+ImGui::GetWindowSize().x,
                                                            panel_min.y+ImGui::GetWindowSize().y);
    std::vector<std::pair<ImVec2,ImVec2>> bounds;
    const auto record = [&] {
        const ImVec2 lo=ImGui::GetItemRectMin(), hi=ImGui::GetItemRectMax();
        if(lo.x<panel_min.x || lo.y<panel_min.y || hi.x>panel_max.x ||
           hi.y>panel_max.y || lo.x<0 || lo.y<0 || hi.x>viewport.x || hi.y>viewport.y)
            ++stats.text_outside;
        bounds.emplace_back(lo,hi);
    };
    const char* heading = tr(state.dialog == OnlineDialog::LeaveRoom ? "LEAVE ROOM?" :
        state.dialog == OnlineDialog::Relays ? "RELAYS" :
        state.dialog == OnlineDialog::RelayForm ? (state.edit_index<0 ? "ADD RELAY" : "EDIT RELAY") :
        state.dialog == OnlineDialog::CreateRoom ? "CREATE ROOM" :
        state.dialog == OnlineDialog::DeleteRelay ? "DELETE RELAY?" : "PASSWORD");
    ImGui::TextColored(ImVec4(.39f,.29f,.12f,1.f), "%s", heading); record();
    ImGui::Separator(); record();
    // key: the DS button (English); label: the English caption key, translated here.
    const auto footer_key = [&](const char* key, const char* label) {
        ImGui::SameLine(0,8.f*scale);
        const ImVec2 at=ImGui::GetCursorScreenPos();
        const std::string shown=hint_label(key);
        const char* caption=tr(label);
        const float key_size=12.f*scale;
        const float caption_size=13.f*scale;
        const ImVec2 ts=font_body()->CalcTextSizeA(key_size,FLT_MAX,0.f,shown.c_str());
        const ImVec2 cap_ts=font_body()->CalcTextSizeA(caption_size,FLT_MAX,0.f,caption);
        const ImVec2 size(std::max(28.f*scale,ts.x+12.f*scale),24.f*scale);
        ImDrawList* draw=ImGui::GetWindowDrawList();
        draw->AddRectFilled(at,ImVec2(at.x+size.x,at.y+size.y),IM_COL32(49,79,53,255),4.f*scale);
        draw->AddRect(at,ImVec2(at.x+size.x,at.y+size.y),IM_COL32(216,188,99,220),4.f*scale,0,1.f*scale);
        draw->AddText(font_body(),key_size,ImVec2(at.x+(size.x-ts.x)*.5f,at.y+(size.y-ts.y)*.5f),
                      IM_COL32(240,215,131,255),shown.c_str());
        ImGui::Dummy(size);
        record();
        ImGui::SameLine(0,6.f*scale);
        const ImVec2 cap_at=ImGui::GetCursorScreenPos();
        draw->AddText(font_body(),caption_size,ImVec2(cap_at.x,cap_at.y+(size.y-cap_ts.y)*.5f),
                      IM_COL32(76,58,34,255),caption);
        ImGui::Dummy(ImVec2(cap_ts.x,size.y));
        record();
    };
    if(state.dialog == OnlineDialog::Relays) {
        const float maximum_list_h=std::max(34.f*scale, height-110.f*scale);
        const float visible_list_h=std::min(relay_list_h,maximum_list_h);
        ImGui::BeginChild("##relay-items",ImVec2(0,visible_list_h),ImGuiChildFlags_Borders);
        ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(117,133,78,255));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(128,145,85,255));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(102,120,68,255));
        for(size_t i=0;i<snapshot.relays.size();++i) {
            if(i>0) ImGui::Spacing();
            const auto& relay=snapshot.relays[i];
            const bool selected=int(i)==state.selection;
            const std::string label=(selected?"> ":"  ")+relay.name+"    "+relay.host+":"+std::to_string(relay.port)+
                (int(i)==snapshot.relay_index?"   "+std::string(tr("Default")):std::string())+
                (relay.official?"   "+std::string(tr("Official")):std::string());
            ImGui::PushStyleColor(ImGuiCol_Text,selected?IM_COL32(255,232,165,255):IM_COL32(76,58,34,255));
            if(ImGui::Selectable(label.c_str(),selected,0,ImVec2(0,34.f*scale))) state.selection=int(i);
            ImGui::PopStyleColor();
            record();
        }
        if(snapshot.relays.empty()) { ImGui::TextDisabled("%s",tr("No saved relays.")); record(); }
        ImGui::PopStyleColor(3);
        ImGui::EndChild();
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        footer_key("A","Use"); footer_key("X","Add"); footer_key("Y","Edit");
        footer_key("Start","Delete"); footer_key("B","Back");
    } else if(state.dialog == OnlineDialog::RelayForm) {
        ImGui::TextUnformatted(tr("Name")); record();
        if(state.focus==0&&state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##relay-name",state.relay_name.data(),state.relay_name.size()); record(); state.field_active|=ImGui::IsItemActive();
        ImGui::TextUnformatted(tr("Address")); record();
        if(state.focus==1&&state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##relay-address",state.relay_host.data(),state.relay_host.size()); record(); state.field_active|=ImGui::IsItemActive();
        ImGui::TextUnformatted(tr("Port")); record();
        if(state.focus==2&&state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##relay-port",state.relay_port.data(),state.relay_port.size(),ImGuiInputTextFlags_CharsDecimal); record(); state.field_active|=ImGui::IsItemActive();
        state.applied_focus=state.focus;
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::Text("%s",tr("Tab / Up-Down: field")); record(); footer_key("A","Save"); footer_key("B","Cancel");
    } else if(state.dialog == OnlineDialog::LeaveRoom) {
        ImGui::TextUnformatted(tr("Leave this room?")); record();
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); footer_key("A","Leave"); footer_key("B","Cancel");
    } else if(state.dialog == OnlineDialog::DeleteRelay) {
        const std::string relay_name=state.selection>=0&&state.selection<int(snapshot.relays.size())
            ? snapshot.relays[size_t(state.selection)].name : std::string(tr("this relay"));
        ImGui::Text(tr("Delete \"%s\"?"),relay_name.c_str()); record();
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); footer_key("A","Delete"); footer_key("B","Cancel");
    } else if(state.dialog == OnlineDialog::CreateRoom) {
        ImGui::TextUnformatted(tr("Room name")); record();
        if(state.focus==0&&state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##room-name",state.room_name.data(),state.room_name.size()); record(); state.field_active|=ImGui::IsItemActive();
        ImGui::TextUnformatted(tr("Password (blank = open)")); record();
        if(state.focus==1&&state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##room-password",state.password.data(),state.password.size(),ImGuiInputTextFlags_Password); record(); state.field_active|=ImGui::IsItemActive();
        state.applied_focus=state.focus;
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        footer_key("A","Create"); footer_key("B","Cancel");
    } else {
        ImGui::TextUnformatted(tr("Password")); record();
        if(state.applied_focus!=state.focus) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1); ImGui::InputText("##join-password",state.password.data(),state.password.size(),ImGuiInputTextFlags_Password); record(); state.field_active|=ImGui::IsItemActive();
        state.applied_focus=state.focus;
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        footer_key("A","Join"); footer_key("B","Cancel");
    }
    // Notices arrive as finished sentences from the caller: looked up by their English text here, so
    // the module that produces one only has to add its key to a translation table.
    if(!state.error.empty()) { ImGui::TextColored(ImVec4(.55f,.18f,.12f,1.f),"%s",tr(state.error.c_str())); record(); }
    for(size_t i=0;i<bounds.size();++i) for(size_t j=i+1;j<bounds.size();++j) {
        const auto& a=bounds[i]; const auto& b=bounds[j];
        if(a.first.x<b.second.x&&a.second.x>b.first.x&&a.first.y<b.second.y&&a.second.y>b.first.y) ++stats.overlaps;
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(9);
    return stats;
}

void draw_online(const OnlineSnapshot& snapshot, int& selection) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o=vp->Pos, z=vp->Size;
    const float s=std::max(.25f,std::min(z.x/1280.f,z.y/800.f));
    draw_backdrop(dl,o,z,s);
    draw_compass_emblem(dl,ImVec2(o.x+75*s,o.y+74*s),42*s);
    ImFont* title=font_title(); ImFont* body=font_body();
    text(dl,title,25*s,ImVec2(o.x+119*s,o.y+58*s),IM_COL32(240,215,131,255),tr("ONLINE PLAY"));
    text(dl,body,14*s,ImVec2(o.x+z.x-90*s,o.y+57*s),IM_COL32(220,198,125,255),KQ9E_VERSION_STRING);
    dl->AddLine(ImVec2(o.x+70*s,o.y+116*s),ImVec2(o.x+z.x-70*s,o.y+116*s),IM_COL32(211,180,85,85),s);
    const std::string relay=snapshot.relay_name+" ("+snapshot.relay_addr+")";
    text(dl,body,18*s,ImVec2(o.x+90*s,o.y+145*s),IM_COL32(244,224,174,255),relay.c_str());
    const RelayState relay_status=relay_state(snapshot.relay_ok,snapshot.relay_failed,
                                              snapshot.relay_heard,snapshot.relay_silent_ms);
    const char* state=relay_status==RelayState::Connected?tr("Connected"):
        relay_status==RelayState::Connecting?tr("Connecting…"):
        snapshot.relay_failed&&!snapshot.relay_error.empty()?tr(snapshot.relay_error.c_str()):tr("Unreachable");
    text(dl,body,16*s,ImVec2(o.x+z.x-220*s,o.y+147*s),
         relay_status==RelayState::Unreachable?IM_COL32(230,130,110,255):IM_COL32(190,205,155,255),state);
    const float x=o.x+80*s, width=z.x-160*s, top=o.y+215*s;
    dl->AddRectFilled(ImVec2(x,top),ImVec2(x+width,o.y+z.y-135*s),IM_COL32(205,187,137,235),8*s);
    const float header_h=40*s;
    dl->AddRectFilled({x+1*s,top+1*s},{x+width-1*s,top+header_h},IM_COL32(174,151,99,255),8*s);
    dl->AddLine({x+8*s,top+header_h},{x+width-8*s,top+header_h},IM_COL32(112,91,51,210),1.5f*s);
    const float cols[] = {x+20*s, x+width*.40f, x+width*.60f, x+width*.74f};
    const char* headers[] = {tr("Room"), tr("Host"), tr("Players"), tr("Status")};
    for (int i=0;i<4;++i) text(dl,body,15*s,ImVec2(cols[i],top+14*s),IM_COL32(86,67,37,255),headers[i]);
    const float rh=56*s;
    for(size_t i=0;i<snapshot.rooms.size();++i) {
        const float y=top+44*s+float(i)*rh;
        const bool selected=int(i)==selection;
        dl->AddRectFilled(ImVec2(x+10*s,y),ImVec2(x+width-10*s,y+rh-4*s),
            selected?IM_COL32(117,133,78,255):(i%2?IM_COL32(220,204,160,255):IM_COL32(229,216,180,255)),5*s);
        dl->AddRectFilled({x+14*s,y+5*s},{cols[1]-12*s,y+rh-9*s},
            selected?IM_COL32(91,110,64,255):IM_COL32(239,227,195,255),4*s);
        dl->AddRect({x+14*s,y+5*s},{cols[1]-12*s,y+rh-9*s},
            selected?IM_COL32(216,188,99,190):IM_COL32(173,145,88,150),4*s);
        const auto& r=snapshot.rooms[i];
        text(dl,body,16*s,ImVec2(x+24*s,y+14*s),selected?IM_COL32(255,232,165,255):IM_COL32(86,67,37,255),r.name.c_str());
        text(dl,body,15*s,ImVec2(cols[1],y+15*s),IM_COL32(86,67,37,255),r.host.c_str());
        const std::string players=std::to_string(r.players)+"/"+std::to_string(r.max_players);
        text(dl,body,15*s,ImVec2(cols[2],y+15*s),IM_COL32(86,67,37,255),players.c_str());
        const char* status=r.playing?tr("In game"):r.locked?tr("Locked"):tr("Open");
        text(dl,body,15*s,ImVec2(cols[3],y+15*s),IM_COL32(86,67,37,255),status);
    }
    if(snapshot.rooms.empty())
        text(dl,body,18*s,ImVec2(x+26*s,top+70*s),IM_COL32(86,67,37,255),tr("No rooms yet: create one."));
    // Notices arrive as finished sentences from the caller: looked up by their English text here.
    const std::string message=!snapshot.notice.empty()?snapshot.notice:snapshot.relay_error;
    if(!message.empty()) text(dl,body,14*s,ImVec2(x,top+width*.0f+std::min(440*s,float(snapshot.rooms.size())*rh+65*s)),
                               IM_COL32(177,166,112,255),tr(message.c_str()));
    const float keyh=28*s,text_size=15*s;
    const char* labels[]={tr("Join"),tr("Back"),tr("Refresh"),tr("Relays"),tr("Create"),tr("Prefs")};
    const std::string keys[]={hint_label("A"),hint_label("B"),
        hint_label(std::string(refresh_hint(g_input_source)).c_str()),
        hint_label("X"),hint_label("Y"),prefs_hint_label()};
    const float widths[]={text_width(body,text_size,labels[0]),text_width(body,text_size,labels[1]),
        text_width(body,text_size,labels[2]),text_width(body,text_size,labels[3]),
        text_width(body,text_size,labels[4]),text_width(body,text_size,labels[5])};
    const auto pill_width=[&](const std::string& label){return std::max(30*s,text_width(body,13*s,label.c_str())+12*s);};
    float group=0.f;
    for(size_t i=0;i<std::size(keys);++i)
        group+=pill_width(keys[i])+9*s+widths[i]+(i+1<std::size(keys)?22*s:0.f);
    float fx=o.x+(z.x-group)*.5f, fy=o.y+z.y-36*s;
    const auto pill=[&](const std::string& label) {
        const float keyw=pill_width(label);
        const ImVec2 lo(fx,fy-keyh), hi(fx+keyw,fy);
        dl->AddRectFilled(lo,hi,IM_COL32(49,79,53,255),5*s);
        dl->AddRect(lo,hi,IM_COL32(216,188,99,210),5*s,0,1*s);
        const ImVec2 p=centered(lo,keyw,keyh,label.c_str(),body,13*s);
        text(dl,body,13*s,p,IM_COL32(240,215,131,255),label.c_str());
        fx+=keyw+9*s;
    };
    const auto caption=[&](const char* value,float width) {
        const ImVec2 p(fx,fy-keyh+(keyh-text_size)*.5f);
        text(dl,body,text_size,p,IM_COL32(239,225,185,255),value);
        fx+=width;
    };
    const auto group_gap=[&] { fx+=22*s; };
    for(size_t i=0;i<std::size(keys);++i) {
        pill(keys[i]); caption(labels[i],widths[i]);
        if(i+1<std::size(keys)) group_gap();
    }
}

}  // namespace kq9e::console_ui
