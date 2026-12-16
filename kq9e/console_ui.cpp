#include "console_ui.hpp"

#include "console_ui_logic.hpp"
#include "imgui.h"
#include <SDL3/SDL.h>
#include "kq9e_version.h"
#include "ui_theme.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>

namespace kq9e::console_ui {
namespace {
constexpr float kPi=3.14159265358979323846f;
constexpr ImU32 gold = IM_COL32(255, 226, 140, 255);
constexpr std::array<const char*, 4> names{"PLAY", "ONLINE", "PREFERENCES", "QUIT"};
constexpr std::array<const char*, 4> subtitles{
    "Begin your quest", "Rooms, relays and chat", "Video, audio, controls", "Leave the game"};
LayoutStats g_layout_stats;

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
}

ImVec4 mix_color(ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t);
}

void line_icon(ImDrawList* dl, int item, ImVec2 c, float s, ImU32 color) {
    const float w = 2.2f * s;
    if (item == 0) {
        dl->AddTriangle(ImVec2(c.x - 17*s,c.y - 22*s), ImVec2(c.x + 23*s,c.y),
                        ImVec2(c.x - 17*s,c.y + 22*s), color, w);
        dl->AddTriangleFilled(ImVec2(c.x - 10*s,c.y - 13*s), ImVec2(c.x + 12*s,c.y),
                              ImVec2(c.x - 10*s,c.y + 13*s), rgba(ImGui::ColorConvertU32ToFloat4(color), .22f));
    } else if (item == 1) {
        dl->AddCircle(c, 23*s, color, 32, w);
        dl->AddLine(ImVec2(c.x - 23*s,c.y), ImVec2(c.x + 23*s,c.y), color, w);
        dl->PathClear(); dl->PathArcTo(c, 23*s, -kPi*.5f, kPi*.5f, 20); dl->PathStroke(color, 0, w);
        dl->PathClear(); dl->PathArcTo(c, 23*s, kPi*.5f, kPi*1.5f, 20); dl->PathStroke(color, 0, w);
        dl->AddLine(ImVec2(c.x,c.y - 23*s), ImVec2(c.x,c.y + 23*s), color, w);
        dl->AddLine(ImVec2(c.x,c.y - 31*s), ImVec2(c.x,c.y - 23*s), color, w);
        dl->AddCircleFilled(ImVec2(c.x,c.y - 32*s), 3*s, color);
    } else if (item == 2) {
        dl->AddCircle(c, 11*s, color, 24, w);
        dl->AddCircle(c, 4*s, color, 16, w);
        for (int i=0;i<8;++i) {
            const float a=kPi*float(i)/4.f, cs=std::cos(a), sn=std::sin(a);
            dl->AddLine(ImVec2(c.x+16*s*cs,c.y+16*s*sn),ImVec2(c.x+25*s*cs,c.y+25*s*sn),color,4*s);
        }
        dl->AddCircle(c, 21*s, color, 24, w);
    } else {
        dl->AddRect(ImVec2(c.x+4*s,c.y-24*s),ImVec2(c.x+24*s,c.y+24*s),color,0.f,0,w);
        dl->AddLine(ImVec2(c.x-25*s,c.y),ImVec2(c.x+10*s,c.y),color,w);
        dl->AddLine(ImVec2(c.x-1*s,c.y-12*s),ImVec2(c.x+11*s,c.y),color,w);
        dl->AddLine(ImVec2(c.x+11*s,c.y),ImVec2(c.x-1*s,c.y+12*s),color,w);
    }
}

ImVec2 centered(ImVec2 p, float width, float height, const char* label, ImFont* font, float size) {
    return ImVec2(p.x + (width - text_width(font,size,label))*.5f, p.y + (height-size)*.5f);
}
}  // namespace

Action draw(int& selection, float quit_progress, std::string_view update_notice, std::string_view update_url) {
    g_layout_stats={};
    selection = wrap_selection(selection);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 origin = vp->Pos, size = vp->Size;
    const bool portrait = size.y > size.x;
    const float s = std::max(.25f, std::min(size.x / 1280.f, size.y / 800.f));
    const float x0=origin.x, y0=origin.y, w=size.x, h=size.y;
    const ImU32 forest=IM_COL32(16,41,27,255), mid=IM_COL32(35,70,45,255);
    dl->AddRectFilledMultiColor(ImVec2(x0,y0),ImVec2(x0+w,y0+h),mid,forest,forest,mid);
    const ImVec2 sweep[] = {ImVec2(x0+w*.12f,y0),ImVec2(x0+w*.24f,y0),ImVec2(x0+w*.57f,y0+h),
                            ImVec2(x0+w*.40f,y0+h)};
    dl->AddConvexPolyFilled(sweep,4,IM_COL32(231,213,149,10));
    const ImU32 frame=IM_COL32(214,183,85,95);
    dl->AddRect(ImVec2(x0+16*s,y0+16*s),ImVec2(x0+w-16*s,y0+h-16*s),frame,0,0,1*s);
    const float tick=12*s, inset=16*s;
    for (int c=0;c<4;++c) {
        const float x=c&1?x0+w-inset:x0+inset, y=c&2?y0+h-inset:y0+inset;
        dl->AddLine(ImVec2(x,y),ImVec2(x+(c&1?-tick:tick),y),IM_COL32(225,196,105,135),1.5f*s);
        dl->AddLine(ImVec2(x,y),ImVec2(x,y+(c&2?-tick:tick)),IM_COL32(225,196,105,135),1.5f*s);
    }

    ImFont* title_font=font_title();
    ImFont* body_font=font_body();
    const ImVec2 vp_max(x0+w,y0+h);
    const float heading_size=22*s, small_size=14*s, label_size=21*s, subtitle_size=14*s;
    const ImVec2 emblem{ x0+106*s, y0+78*s };
    draw_compass_emblem(dl,emblem,46*s);
    const ImVec2 title_at(x0+142*s,y0+65*s);
    check_text(g_layout_stats,origin,vp_max,title_font,heading_size,title_at,"FOUR SWORDS RECOMP");
    text(dl,title_font,heading_size,title_at,IM_COL32(240,215,131,255),"FOUR SWORDS RECOMP");
    const float version_x=x0+w-92*s;
    if (!update_notice.empty()) {
        std::string notice(update_notice);
        const ImVec2 version_at(version_x,y0+56*s);
        const float available = std::max(0.f, version_x - (x0 + 300*s) - 8*s);
        if (portrait)
            notice = "Update: " + notice.substr(notice.find_last_of(' ') + 1);
        else if (text_width(body_font, small_size, notice.c_str()) > available)
            notice = "Update: " + notice.substr(notice.find_last_of(' ') + 1);
        const ImVec2 notice_at(std::max(x0+300*s,version_x-text_width(body_font,small_size,notice.c_str())-8*s),y0+56*s);
        check_text(g_layout_stats,origin,vp_max,body_font,small_size,notice_at,notice.c_str());
        text(dl,body_font,small_size,notice_at,IM_COL32(240,215,131,255),notice.c_str());
        const ImVec2 notice_size(text_width(body_font,small_size,notice.c_str()),small_size);
        const ImVec2 notice_max(notice_at.x+notice_size.x,notice_at.y+notice_size.y);
        const bool notice_hovered = ImGui::IsMouseHoveringRect(notice_at, notice_max);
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
        const float card_h=selected?ch:(portrait?ch*.89f:310*s);
        const float cy=portrait?top+i*(ch+gap):(selected?top:top+(ch-card_h)*.5f);
        const float cx=portrait?left:left+i*(cw+gap);
        const ImVec2 lo(cx,cy), hi(cx+cw,cy+card_h);
        for(int j=0;j<i;++j) {
            const float prior_h=j==selection?ch:(portrait?ch*.89f:310*s);
            const float prior_y=portrait?top+j*(ch+gap):(j==selection?top:top+(ch-prior_h)*.5f);
            const float prior_x=portrait?left:left+j*(cw+gap);
            if(cx<prior_x+cw&&cx+cw>prior_x&&cy<prior_y+prior_h&&cy+card_h>prior_y) ++g_layout_stats.overlaps;
        }
        if(mouse.x>=lo.x&&mouse.x<=hi.x&&mouse.y>=lo.y&&mouse.y<=hi.y) {
            selection=i;
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) action=Action(i);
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
        const ImVec2 title_pos=centered(ImVec2(cx,cy+17*s),cw,48*s,names[i],title_font,label_size);
        check_text(g_layout_stats,origin,vp_max,title_font,label_size,title_pos,names[i]);
        text(dl,title_font,label_size,title_pos,label,names[i]);
        line_icon(dl,i,ImVec2(cx+cw*.5f,cy+card_h*.64f),s,selected?gold:dark_text);
        const float sub_w=text_width(body_font,subtitle_size,subtitles[i]);
        const ImVec2 subtitle_at(cx+(cw-sub_w)*.5f,cy+card_h-37*s);
        check_text(g_layout_stats,origin,vp_max,body_font,subtitle_size,subtitle_at,subtitles[i]);
        text(dl,body_font,subtitle_size,subtitle_at,
             selected?gold:dark_text,subtitles[i]);
        if(selected && i==int(Item::Quit) && shown_quit_progress>0.f) {
            const float radius=43*s;
            dl->PathClear();
            dl->PathArcTo(ImVec2(cx+cw*.5f,cy+card_h*.64f),radius,-kPi*.5f,
                          -kPi*.5f+2*kPi*std::clamp(shown_quit_progress,0.f,1.f),48);
            dl->PathStroke(gold,0,4*s);
        }
    }

    const char* chord="In game: R3 Online · Hold L2+R2 Switch screen · Hold Start+Select Back here";
    const float chord_size=12*s, chord_w=text_width(body_font,chord_size,chord);
    const ImVec2 chord_at(x0+(w-chord_w)*.5f,y0+h-121*s);
    check_text(g_layout_stats,origin,vp_max,body_font,chord_size,chord_at,chord);
    text(dl,body_font,chord_size,chord_at,IM_COL32(177,166,112,255),chord);
    dl->AddLine(ImVec2(x0+90*s,y0+h-103*s),ImVec2(x0+w-90*s,y0+h-103*s),IM_COL32(207,177,78,75),1*s);
    const char* nav="Navigate",*select="Select",*back="Back";
    const float keyh=28*s, keyw=30*s, spacing=10*s;
    const float textsize=15*s, navw=text_width(body_font,textsize,nav), selw=text_width(body_font,textsize,select), backw=text_width(body_font,textsize,back);
    const float group=2*keyw+4*s+spacing+navw+30*s+keyw+spacing+selw+30*s+keyw+spacing+backw;
    float fx=x0+(w-group)*.5f, fy=y0+h-68*s;
    const auto key=[&](const char* v,int arrow=0){dl->AddRectFilled(ImVec2(fx,fy-keyh),ImVec2(fx+keyw,fy),IM_COL32(49,79,53,255),5*s);dl->AddRect(ImVec2(fx,fy-keyh),ImVec2(fx+keyw,fy),IM_COL32(216,188,99,210),5*s,0,1*s);if(arrow){const float cy=fy-keyh*.5f, cx=fx+keyw*.5f, d=float(arrow);dl->AddLine(ImVec2(cx-6*s*d,cy),ImVec2(cx+6*s*d,cy),gold,1.8f*s);dl->AddLine(ImVec2(cx+6*s*d,cy),ImVec2(cx+1*s*d,cy-5*s),gold,1.8f*s);dl->AddLine(ImVec2(cx+6*s*d,cy),ImVec2(cx+1*s*d,cy+5*s),gold,1.8f*s);}else{const ImVec2 p=centered(ImVec2(fx,fy-keyh),keyw,keyh,v,body_font,13*s);check_text(g_layout_stats,origin,vp_max,body_font,13*s,p,v);text(dl,body_font,13*s,p,gold,v);}fx+=keyw+4*s;};
    key("",-1);key("",1);const ImVec2 nav_at(fx,fy-keyh+(keyh-textsize)*.5f);check_text(g_layout_stats,origin,vp_max,body_font,textsize,nav_at,nav);text(dl,body_font,textsize,nav_at,IM_COL32(239,225,185,255),nav);fx+=navw+30*s;
    key("A");const ImVec2 select_at(fx,fy-keyh+(keyh-textsize)*.5f);check_text(g_layout_stats,origin,vp_max,body_font,textsize,select_at,select);text(dl,body_font,textsize,select_at,IM_COL32(239,225,185,255),select);fx+=selw+30*s;
    key("B");const ImVec2 back_at(fx,fy-keyh+(keyh-textsize)*.5f);check_text(g_layout_stats,origin,vp_max,body_font,textsize,back_at,back);text(dl,body_font,textsize,back_at,IM_COL32(239,225,185,255),back);
    return action;
}

LayoutStats last_layout_stats() { return g_layout_stats; }

void draw_online(const OnlineSnapshot& snapshot, int& selection) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o=vp->Pos, z=vp->Size;
    const float s=std::max(.25f,std::min(z.x/1280.f,z.y/800.f));
    dl->AddRectFilledMultiColor(o,ImVec2(o.x+z.x,o.y+z.y),IM_COL32(35,70,45,255),
        IM_COL32(16,41,27,255),IM_COL32(16,41,27,255),IM_COL32(35,70,45,255));
    dl->AddRect(ImVec2(o.x+16*s,o.y+16*s),ImVec2(o.x+z.x-16*s,o.y+z.y-16*s),
        IM_COL32(214,183,85,95),0,0,1*s);
    draw_compass_emblem(dl,ImVec2(o.x+75*s,o.y+74*s),42*s);
    ImFont* title=font_title(); ImFont* body=font_body();
    text(dl,title,25*s,ImVec2(o.x+119*s,o.y+58*s),IM_COL32(240,215,131,255),"ONLINE PLAY");
    text(dl,body,14*s,ImVec2(o.x+z.x-90*s,o.y+57*s),IM_COL32(220,198,125,255),KQ9E_VERSION_STRING);
    dl->AddLine(ImVec2(o.x+70*s,o.y+116*s),ImVec2(o.x+z.x-70*s,o.y+116*s),IM_COL32(211,180,85,85),s);
    const std::string relay="< "+snapshot.relay_name+" ("+snapshot.relay_addr+") >";
    text(dl,body,18*s,ImVec2(o.x+90*s,o.y+145*s),IM_COL32(244,224,174,255),relay.c_str());
    const char* state=snapshot.relay_ok?"Connected":snapshot.relay_failed?snapshot.relay_error.c_str():"Connecting…";
    text(dl,body,16*s,ImVec2(o.x+z.x-220*s,o.y+147*s),
         snapshot.relay_failed?IM_COL32(230,130,110,255):IM_COL32(190,205,155,255),state);
    const float x=o.x+80*s, width=z.x-160*s, top=o.y+215*s;
    dl->AddRectFilled(ImVec2(x,top),ImVec2(x+width,o.y+z.y-135*s),IM_COL32(205,187,137,235),8*s);
    const float cols[] = {x+20*s, x+width*.40f, x+width*.60f, x+width*.74f};
    const char* headers[] = {"Room", "Host", "Players", "Status"};
    for (int i=0;i<4;++i) text(dl,body,15*s,ImVec2(cols[i],top+14*s),IM_COL32(86,67,37,255),headers[i]);
    const float rh=56*s;
    for(size_t i=0;i<snapshot.rooms.size();++i) {
        const float y=top+44*s+float(i)*rh;
        const bool selected=int(i)==selection;
        dl->AddRectFilled(ImVec2(x+10*s,y),ImVec2(x+width-10*s,y+rh-4*s),
            selected?IM_COL32(117,133,78,255):IM_COL32(220,204,160,255),5*s);
        const auto& r=snapshot.rooms[i];
        text(dl,body,16*s,ImVec2(x+24*s,y+14*s),selected?IM_COL32(255,232,165,255):IM_COL32(86,67,37,255),r.name.c_str());
        text(dl,body,15*s,ImVec2(cols[1],y+15*s),IM_COL32(86,67,37,255),r.host.c_str());
        const std::string players=std::to_string(r.players)+"/"+std::to_string(r.max_players);
        text(dl,body,15*s,ImVec2(cols[2],y+15*s),IM_COL32(86,67,37,255),players.c_str());
        const char* status=r.playing?"In game":r.locked?"Locked":"Open";
        text(dl,body,15*s,ImVec2(cols[3],y+15*s),IM_COL32(86,67,37,255),status);
    }
    if(snapshot.rooms.empty())
        text(dl,body,18*s,ImVec2(x+26*s,top+70*s),IM_COL32(86,67,37,255),"No rooms yet: create one.");
    const std::string message=!snapshot.notice.empty()?snapshot.notice:snapshot.relay_error;
    if(!message.empty()) text(dl,body,14*s,ImVec2(x,top+width*.0f+std::min(440*s,float(snapshot.rooms.size())*rh+65*s)),
                               IM_COL32(177,166,112,255),message.c_str());
    const float keyh=28*s, keyw=30*s, gap=10*s, text_size=15*s;
    const char* labels[]={"Select","Relay","Join","Back","Refresh"};
    const float widths[]={text_width(body,text_size,labels[0]),text_width(body,text_size,labels[1]),
        text_width(body,text_size,labels[2]),text_width(body,text_size,labels[3]),
        text_width(body,text_size,labels[4])};
    const float group=(2*keyw+4*s+gap+widths[0])+22*s+
        (2*keyw+4*s+gap+widths[1])+22*s+
        (keyw+gap+widths[2])+22*s+(keyw+gap+widths[3])+22*s+(keyw+gap+widths[4]);
    float fx=o.x+(z.x-group)*.5f, fy=o.y+z.y-36*s;
    const auto pill=[&](const char* label,int arrow=0) {
        const ImVec2 lo(fx,fy-keyh), hi(fx+keyw,fy);
        dl->AddRectFilled(lo,hi,IM_COL32(49,79,53,255),5*s);
        dl->AddRect(lo,hi,IM_COL32(216,188,99,210),5*s,0,1*s);
        if(arrow) {
            const float cx=fx+keyw*.5f, cy=fy-keyh*.5f, d=5*s;
            const ImVec2 tri[3]={{cx+(arrow<0?-d:d),cy},{cx+(arrow<0?d:-d),cy-d},{cx+(arrow<0?d:-d),cy+d}};
            dl->AddTriangleFilled(tri[0],tri[1],tri[2],IM_COL32(240,215,131,255));
        } else {
            const ImVec2 p=centered(lo,keyw,keyh,label,body,13*s);
            text(dl,body,13*s,p,IM_COL32(240,215,131,255),label);
        }
        fx+=keyw+4*s;
    };
    const auto caption=[&](const char* value,float width) {
        const ImVec2 p(fx,fy-keyh+(keyh-text_size)*.5f);
        text(dl,body,text_size,p,IM_COL32(239,225,185,255),value);
        fx+=width;
    };
    const auto group_gap=[&] { fx+=22*s; };
    pill("",-1); pill("",1); fx-=4*s; caption(labels[0],widths[0]); group_gap();
    pill("",-1); pill("",1); fx-=4*s; caption(labels[1],widths[1]); group_gap();
    pill("A"); caption(labels[2],widths[2]); group_gap();
    pill("B"); caption(labels[3],widths[3]); group_gap();
    pill("R"); caption(labels[4],widths[4]);
}

}  // namespace kq9e::console_ui
