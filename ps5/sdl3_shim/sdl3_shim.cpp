// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted in part from PokeMMO-Prospero (GPL-3.0-or-later), loader/platform/ps5/platform_ps5.c.
// This A1 layer intentionally owns only SDL core, timing, window, input, and utility APIs.
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include <string>
#include <cctype>
#include <algorithm>
#include <sys/stat.h>
#ifdef __PROSPERO__
#include <unistd.h>
extern "C" {
int sceUserServiceInitialize(void *);
int sceUserServiceGetInitialUser(int *);
int scePadInit(void);
int scePadOpen(int, int, int, const void *);
int scePadReadState(int, void *);
}
extern "C" int sceSystemServiceLoadExec(const char* path, char* const* arguments);
#endif

extern "C" void kq9e_ps5_surface_size(int* w, int* h);

namespace {
using Clock = std::chrono::steady_clock;
const auto epoch = Clock::now();
std::string basepath_probe_report;
struct Window { Uint32 id = 1; int w = 1920, h = 1080; Uint32 flags = SDL_WINDOW_FULLSCREEN; };
Window window;
}
struct SDL_Gamepad { int id; bool open; };
namespace {
SDL_Gamepad pad_object{1,false};
struct PadData {
    Uint32 buttons; Uint8 lx, ly, rx, ry, l2, r2, pad0[2];
    float orientation[4], acceleration[3], angular[3];
    Uint8 touch_count, touch_pad[7];
    struct { Uint16 x, y; Uint8 id, reserved[3]; } touch[2];
    Sint32 connected; Uint8 rest[40];
};
static_assert(sizeof(PadData)==120 && offsetof(PadData,connected)==0x4c);
int pad_handle = -1;
std::once_flag pad_once;
PadData latest{};
std::mutex event_mutex;
std::mutex error_mutex;
std::vector<SDL_Event> events;
std::string error_text;
void set_error(const char *s) { std::lock_guard<std::mutex> lock(error_mutex); error_text=s?s:""; }
bool keyboard[SDL_SCANCODE_COUNT]{};
Uint32 buttons(SDL_GamepadButton b) {
    switch(b) {
    case SDL_GAMEPAD_BUTTON_SOUTH:return 0x4000; case SDL_GAMEPAD_BUTTON_EAST:return 0x2000;
    case SDL_GAMEPAD_BUTTON_WEST:return 0x8000; case SDL_GAMEPAD_BUTTON_NORTH:return 0x1000;
    case SDL_GAMEPAD_BUTTON_START:return 0x8;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:return 0x2; case SDL_GAMEPAD_BUTTON_RIGHT_STICK:return 0x4;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:return 0x400; case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:return 0x800;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:return 0x10; case SDL_GAMEPAD_BUTTON_DPAD_DOWN:return 0x40;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:return 0x80; case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:return 0x20;
    case SDL_GAMEPAD_BUTTON_BACK:return 0x100000;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD:return 0x100000; // Touchpad click is both Back/Select and Touchpad; PS5's Create/Share button is system-owned and never mapped.
    default:return 0;
    }
}
Sint16 stick(Uint8 value) { int v=(int(value)-128)*258; v=std::clamp(v,-32767,32767); return static_cast<Sint16>(v); }
Sint16 trigger(Uint8 value) { return static_cast<Sint16>(value*32767/255); }
void init_pad() {
#ifdef __PROSPERO__
    int user=-1; sceUserServiceInitialize(nullptr);
    if (sceUserServiceGetInitialUser(&user)==0 && scePadInit()>=0) pad_handle=scePadOpen(user,0,0,nullptr);
#endif
}
void refresh_pad() {
    std::call_once(pad_once, init_pad);
#ifdef __PROSPERO__
    PadData next{};
    if (pad_handle>=0 && scePadReadState(pad_handle,&next)>=0) {
        latest=next;
    }
#endif
}
}

extern "C" {
bool SDL_Init(SDL_InitFlags) {
    std::call_once(pad_once,init_pad);
    return true;
}
void SDL_Quit(void) {
#ifdef __PROSPERO__
    const int result = sceSystemServiceLoadExec("exit", nullptr);
    fprintf(stderr, "quit: sceSystemServiceLoadExec(exit)=0x%x, ending the process\n", (unsigned)result);
    SDL_Delay(2000);
    _exit(0);
#endif
}
bool SDL_SetHint(const char *, const char *) { return true; }
bool SDL_ResetHint(const char *) { return true; }
const char *SDL_GetError(void) { std::lock_guard<std::mutex> lock(error_mutex); return error_text.c_str(); }
bool SDL_SetError(SDL_PRINTF_FORMAT_STRING const char *fmt, ...) SDL_PRINTF_VARARG_FUNC(1) {
    char message[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt ? fmt : "", args);
    va_end(args);
    set_error(message);
    return false;
}
int SDL_strcasecmp(const char *str1, const char *str2) {
    while (*str1 && *str2) {
        const int a = std::tolower(static_cast<unsigned char>(*str1++));
        const int b = std::tolower(static_cast<unsigned char>(*str2++));
        if (a != b) return a - b;
    }
    return std::tolower(static_cast<unsigned char>(*str1)) -
           std::tolower(static_cast<unsigned char>(*str2));
}
void SDL_Log(const char *fmt, ...) { va_list ap; va_start(ap,fmt); std::vfprintf(stderr,fmt,ap); std::fputc('\n',stderr); va_end(ap); }
void SDL_LogDebug(int, const char *fmt, ...) { va_list ap; va_start(ap,fmt); std::vfprintf(stderr,fmt,ap); std::fputc('\n',stderr); va_end(ap); }
int SDL_snprintf(char *s, size_t n, SDL_PRINTF_FORMAT_STRING const char *fmt, ...) { va_list ap; va_start(ap,fmt); int r=std::vsnprintf(s,n,fmt,ap); va_end(ap); return r; }
void SDL_free(void *p) { std::free(p); }
char *SDL_strdup(const char *s) { if(!s)return nullptr; auto n=std::strlen(s)+1; auto *p=static_cast<char*>(std::malloc(n)); if(p)std::memcpy(p,s,n); return p; }
SDL_Locale **SDL_GetPreferredLocales(int *count) { if(count)*count=0; return nullptr; }
Uint64 SDL_GetTicksNS(void) { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-epoch).count(); }
Uint64 SDL_GetTicks(void) { return SDL_GetTicksNS()/1000000; }
void SDL_Delay(Uint32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void SDL_DelayPrecise(Uint64 ns) { std::this_thread::sleep_for(std::chrono::nanoseconds(ns)); }
Uint64 SDL_GetPerformanceCounter(void) { return SDL_GetTicksNS(); }
Uint64 SDL_GetPerformanceFrequency(void) { return 1000000000ull; }
SDL_Window *SDL_CreateWindow(const char *, int, int, SDL_WindowFlags flags) {
    int _w=1920,_h=1080;
    kq9e_ps5_surface_size(&_w,&_h); if(_w<=0)_w=1920; if(_h<=0)_h=1080;
    window.w=_w; window.h=_h; window.flags=flags|SDL_WINDOW_FULLSCREEN; return reinterpret_cast<SDL_Window*>(&window); }
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *) { return window.flags; }
SDL_WindowID SDL_GetWindowID(SDL_Window *) { return 1; }
SDL_PropertiesID SDL_GetWindowProperties(SDL_Window *) { return 0; }
void *SDL_GetPointerProperty(SDL_PropertiesID,const char *,void *) { return nullptr; }
bool SDL_GetWindowSize(SDL_Window *, int *w, int *h) { if(w)*w=window.w;if(h)*h=window.h;return true; }
bool SDL_GetWindowSizeInPixels(SDL_Window *,int *w,int *h) { if(w)*w=window.w;if(h)*h=window.h;return true; }
bool SDL_GetWindowPosition(SDL_Window *,int *x,int *y) { if(x)*x=0;if(y)*y=0;return true; }
float SDL_GetWindowDisplayScale(SDL_Window *) { return float(window.h)/1080.0f; }
float SDL_GetWindowPixelDensity(SDL_Window *) { return 1.0f; }
bool SDL_SetWindowFullscreen(SDL_Window *,bool) { window.flags|=SDL_WINDOW_FULLSCREEN;return true; }
bool SDL_SetWindowSize(SDL_Window *,int,int) {
    int _ow=1920,_oh=1080;
    kq9e_ps5_surface_size(&_ow,&_oh); if(_ow<=0)_ow=1920; if(_oh<=0)_oh=1080;
    window.w=_ow; window.h=_oh;
    return true;
}
bool SDL_SetWindowPosition(SDL_Window *,int,int) { return true; }
bool SDL_SetWindowMinimumSize(SDL_Window *,int,int) { return true; }
bool SDL_SetWindowIcon(SDL_Window *,SDL_Surface *) { return true; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *) { return 1; }
bool SDL_GetDisplayUsableBounds(SDL_DisplayID,SDL_Rect *r) {
    if(!r)return false;
    int _w=1920,_h=1080;
    kq9e_ps5_surface_size(&_w,&_h); if(_w<=0)_w=1920; if(_h<=0)_h=1080;
    *r={0,0,_w,_h}; return true;
}
SDL_Window *SDL_GetWindowFromID(SDL_WindowID id) { return id==1?reinterpret_cast<SDL_Window*>(&window):nullptr; }
SDL_Window *SDL_GetKeyboardFocus(void) { return reinterpret_cast<SDL_Window*>(&window); }
const char *SDL_GetCurrentVideoDriver(void) { return "ps5"; }
SDL_Cursor *SDL_CreateSystemCursor(SDL_SystemCursor) { return nullptr; }
bool SDL_HideCursor(void) { return true; }
bool SDL_ShowCursor(void) { return true; }
bool SDL_SetCursor(SDL_Cursor *) { return true; }
SDL_Cursor *SDL_GetCursor(void) { return nullptr; }
void SDL_DestroyCursor(SDL_Cursor *) {}
bool SDL_SetClipboardText(const char *) { return false; }
char *SDL_GetClipboardText(void) { return SDL_strdup(""); }
bool SDL_HasClipboardText(void) { return false; }
void SDL_WarpMouseInWindow(SDL_Window *,float,float) {}
bool SDL_CaptureMouse(bool) { return false; }
bool SDL_SetWindowRelativeMouseMode(SDL_Window *,bool) { return false; }
bool SDL_GetWindowRelativeMouseMode(SDL_Window *) { return false; }
bool SDL_PollEvent(SDL_Event *out) {
    refresh_pad();
    std::lock_guard<std::mutex> l(event_mutex);
    static PadData previous{};
    if (!previous.connected && latest.connected) {
        SDL_Event e{}; e.type=SDL_EVENT_GAMEPAD_ADDED; e.gdevice.which=1; events.push_back(e);
    } else if (previous.connected && !latest.connected) {
        SDL_Event e{}; e.type=SDL_EVENT_GAMEPAD_REMOVED; e.gdevice.which=1; events.push_back(e);
    }
    if (latest.connected) {
        for (int b=0;b<SDL_GAMEPAD_BUTTON_COUNT;b++) {
            Uint32 bit=buttons(static_cast<SDL_GamepadButton>(b));
            if (!bit || ((latest.buttons^previous.buttons)&bit)==0) continue;
            SDL_Event e{}; e.type=(latest.buttons&bit)?SDL_EVENT_GAMEPAD_BUTTON_DOWN:SDL_EVENT_GAMEPAD_BUTTON_UP;
            e.gbutton.which=1; e.gbutton.button=static_cast<Uint8>(b); e.gbutton.down=(latest.buttons&bit)!=0; events.push_back(e);
        }
        const Sint16 now[]={stick(latest.lx),stick(latest.ly),stick(latest.rx),stick(latest.ry),trigger(latest.l2),trigger(latest.r2)};
        const Sint16 old[]={stick(previous.lx),stick(previous.ly),stick(previous.rx),stick(previous.ry),trigger(previous.l2),trigger(previous.r2)};
        for(int a=0;a<SDL_GAMEPAD_AXIS_COUNT;a++) if(now[a]!=old[a]) { SDL_Event e{};e.type=SDL_EVENT_GAMEPAD_AXIS_MOTION;e.gaxis.which=1;e.gaxis.axis=static_cast<Uint8>(a);e.gaxis.value=now[a];events.push_back(e); }
        for(int f=0;f<2;f++) {
            bool was=f<previous.touch_count, is=f<latest.touch_count;
            if(was!=is || (was && is && (previous.touch[f].x!=latest.touch[f].x || previous.touch[f].y!=latest.touch[f].y))) {
                SDL_Event e{};e.type=!was?SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:!is?SDL_EVENT_GAMEPAD_TOUCHPAD_UP:SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION;
                e.gtouchpad.which=1;e.gtouchpad.finger=latest.touch[f].id;
                e.gtouchpad.x=latest.touch[f].x/1919.0f;e.gtouchpad.y=latest.touch[f].y/1079.0f;e.gtouchpad.pressure=is?1.0f:0.0f;events.push_back(e);
            }
        }
    }
    previous=latest;
    if(!out)return false;
    if(events.empty())return false;
    *out=events.front(); events.erase(events.begin()); return true;
}
SDL_JoystickID *SDL_GetGamepads(int *count) { refresh_pad(); if(count)*count=latest.connected?1:0; if(!latest.connected)return nullptr; auto *ids=static_cast<SDL_JoystickID*>(std::malloc(2*sizeof(SDL_JoystickID)));if(ids){ids[0]=1;ids[1]=0;}else if(count)*count=0;return ids; }
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { refresh_pad(); if(id!=1||!latest.connected)return nullptr;pad_object.open=true;return &pad_object; }
void SDL_CloseGamepad(SDL_Gamepad *p) { if(p)p->open=false; }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *) { return 1; }
SDL_Gamepad *SDL_GetGamepadFromID(SDL_JoystickID id) { return id==1&&pad_object.open?&pad_object:nullptr; }
const char *SDL_GetGamepadName(SDL_Gamepad *) { return "DualSense Wireless Controller"; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *) { return SDL_GAMEPAD_TYPE_PS5; }
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *) { return 0x054c; }
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *) { return 0x0ce6; }
bool SDL_GetGamepadButton(SDL_Gamepad *gamepad,SDL_GamepadButton b) { refresh_pad();if(gamepad!=&pad_object||!pad_object.open||!latest.connected)return false;Uint32 bit=buttons(b);return bit&&(latest.buttons&bit); }
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *,SDL_GamepadAxis a) { refresh_pad(); switch(a){case SDL_GAMEPAD_AXIS_LEFTX:return stick(latest.lx);case SDL_GAMEPAD_AXIS_LEFTY:return stick(latest.ly);case SDL_GAMEPAD_AXIS_RIGHTX:return stick(latest.rx);case SDL_GAMEPAD_AXIS_RIGHTY:return stick(latest.ry);case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:return trigger(latest.l2);case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:return trigger(latest.r2);default:return 0;} }
int SDL_GetNumGamepadTouchpads(SDL_Gamepad *) { refresh_pad();return latest.connected?1:0; }
const char *SDL_GetGamepadStringForType(SDL_GamepadType) { return "ps5"; }
const char *SDL_GetGamepadStringForButton(SDL_GamepadButton b) { static const char *names[]={"a","b","x","y","back","guide","start","leftstick","rightstick","leftshoulder","rightshoulder","dpup","dpdown","dpleft","dpright","misc1","rightpaddle1","leftpaddle1","rightpaddle2","leftpaddle2","touchpad","misc2","misc3","misc4","misc5","misc6"}; return b>=0&&b<SDL_GAMEPAD_BUTTON_COUNT?names[b]:"invalid"; }
const char *SDL_GetGamepadStringForAxis(SDL_GamepadAxis a) { static const char *names[]={"leftx","lefty","rightx","righty","lefttrigger","righttrigger"};return a>=0&&a<SDL_GAMEPAD_AXIS_COUNT?names[a]:"invalid"; }
SDL_GamepadButton SDL_GetGamepadButtonFromString(const char *s) { if(!s)return SDL_GAMEPAD_BUTTON_INVALID; for(int i=0;i<SDL_GAMEPAD_BUTTON_COUNT;i++)if(!SDL_strcasecmp(s,SDL_GetGamepadStringForButton((SDL_GamepadButton)i)))return (SDL_GamepadButton)i;return SDL_GAMEPAD_BUTTON_INVALID; }
SDL_GamepadAxis SDL_GetGamepadAxisFromString(const char *s) { if(!s)return SDL_GAMEPAD_AXIS_INVALID; for(int i=0;i<SDL_GAMEPAD_AXIS_COUNT;i++)if(!SDL_strcasecmp(s,SDL_GetGamepadStringForAxis((SDL_GamepadAxis)i)))return (SDL_GamepadAxis)i;return SDL_GAMEPAD_AXIS_INVALID; }
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabelForType(SDL_GamepadType,SDL_GamepadButton b) { return b==SDL_GAMEPAD_BUTTON_SOUTH?SDL_GAMEPAD_BUTTON_LABEL_CROSS:b==SDL_GAMEPAD_BUTTON_EAST?SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:b==SDL_GAMEPAD_BUTTON_WEST?SDL_GAMEPAD_BUTTON_LABEL_SQUARE:b==SDL_GAMEPAD_BUTTON_NORTH?SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN; }
const bool *SDL_GetKeyboardState(int *n) { if(n)*n=SDL_SCANCODE_COUNT; return keyboard; }
SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode k,SDL_Keymod *m) {
    if(m)*m=SDL_KMOD_NONE;
    if(k>='a'&&k<='z')return static_cast<SDL_Scancode>(SDL_SCANCODE_A+k-'a');
    if(k>='1'&&k<='9')return static_cast<SDL_Scancode>(SDL_SCANCODE_1+k-'1');
    if(k=='0')return SDL_SCANCODE_0;
    switch(k){case SDLK_RETURN:return SDL_SCANCODE_RETURN;case SDLK_ESCAPE:return SDL_SCANCODE_ESCAPE;case SDLK_BACKSPACE:return SDL_SCANCODE_BACKSPACE;case SDLK_TAB:return SDL_SCANCODE_TAB;case SDLK_SPACE:return SDL_SCANCODE_SPACE;case SDLK_DELETE:return SDL_SCANCODE_DELETE;case SDLK_UP:return SDL_SCANCODE_UP;case SDLK_DOWN:return SDL_SCANCODE_DOWN;case SDLK_LEFT:return SDL_SCANCODE_LEFT;case SDLK_RIGHT:return SDL_SCANCODE_RIGHT;case SDLK_F1:return SDL_SCANCODE_F1;case SDLK_F2:return SDL_SCANCODE_F2;case SDLK_F3:return SDL_SCANCODE_F3;case SDLK_F4:return SDL_SCANCODE_F4;case SDLK_F5:return SDL_SCANCODE_F5;case SDLK_F6:return SDL_SCANCODE_F6;case SDLK_F7:return SDL_SCANCODE_F7;case SDLK_F8:return SDL_SCANCODE_F8;case SDLK_F9:return SDL_SCANCODE_F9;case SDLK_F10:return SDL_SCANCODE_F10;case SDLK_F11:return SDL_SCANCODE_F11;case SDLK_F12:return SDL_SCANCODE_F12;case SDLK_RSHIFT:return SDL_SCANCODE_RSHIFT;default:return SDL_SCANCODE_UNKNOWN;}
}
const char *SDL_GetScancodeName(SDL_Scancode s) { if(s>=SDL_SCANCODE_A&&s<=SDL_SCANCODE_Z){static char c[2];c[0]='A'+s-SDL_SCANCODE_A;c[1]=0;return c;}if(s>=SDL_SCANCODE_1&&s<=SDL_SCANCODE_9){static char c[2];c[0]='1'+s-SDL_SCANCODE_1;c[1]=0;return c;}switch(s){case SDL_SCANCODE_RETURN:return "Return";case SDL_SCANCODE_ESCAPE:return "Escape";case SDL_SCANCODE_BACKSPACE:return "Backspace";case SDL_SCANCODE_TAB:return "Tab";case SDL_SCANCODE_SPACE:return "Space";case SDL_SCANCODE_DELETE:return "Delete";case SDL_SCANCODE_UP:return "Up";case SDL_SCANCODE_DOWN:return "Down";case SDL_SCANCODE_LEFT:return "Left";case SDL_SCANCODE_RIGHT:return "Right";case SDL_SCANCODE_RSHIFT:return "Right Shift";default:if(s>=SDL_SCANCODE_F1&&s<=SDL_SCANCODE_F12){static char f[4];std::snprintf(f,sizeof(f),"F%d",int(s-SDL_SCANCODE_F1+1));return f;}return "";}}
const char *SDL_GetKeyName(SDL_Keycode k) { if(k>='a'&&k<='z'){static char n[2];n[0]=char(k-'a'+'A');n[1]=0;return n;}if(k>='0'&&k<='9'){static char n[2];n[0]=char(k);n[1]=0;return n;}switch(k){case SDLK_RETURN:return "Return";case SDLK_ESCAPE:return "Escape";case SDLK_BACKSPACE:return "Backspace";case SDLK_TAB:return "Tab";case SDLK_SPACE:return "Space";case SDLK_DELETE:return "Delete";case SDLK_UP:return "Up";case SDLK_DOWN:return "Down";case SDLK_LEFT:return "Left";case SDLK_RIGHT:return "Right";case SDLK_RSHIFT:return "Right Shift";default:if(k>=SDLK_F1&&k<=SDLK_F12)return SDL_GetScancodeName(static_cast<SDL_Scancode>(SDL_SCANCODE_F1+k-SDLK_F1));return "";} }
SDL_Keycode SDL_GetKeyFromName(const char *s) { if(!s)return SDLK_UNKNOWN;for(char c='A';c<='Z';c++)if(s[0]==c&&s[1]==0)return c-'A'+'a';for(char c='0';c<='9';c++)if(s[0]==c&&s[1]==0)return c;const char *names[]={"Return","Escape","Backspace","Tab","Space","Delete","Up","Down","Left","Right","Right Shift"};SDL_Keycode keys[]={SDLK_RETURN,SDLK_ESCAPE,SDLK_BACKSPACE,SDLK_TAB,SDLK_SPACE,SDLK_DELETE,SDLK_UP,SDLK_DOWN,SDLK_LEFT,SDLK_RIGHT,SDLK_RSHIFT};for(size_t i=0;i<11;i++)if(!SDL_strcasecmp(s,names[i]))return keys[i];for(int i=1;i<=12;i++){char f[4];std::snprintf(f,sizeof(f),"F%d",i);if(!SDL_strcasecmp(s,f))return SDLK_F1+i-1;}return SDLK_UNKNOWN; }
bool SDL_StartTextInput(SDL_Window *) { return true; }
bool SDL_StopTextInput(SDL_Window *) { return true; }
bool SDL_SetTextInputArea(SDL_Window *,const SDL_Rect *,int) { return true; }
SDL_MouseButtonFlags SDL_GetMouseState(float *x,float *y) { if(x)*x=0;if(y)*y=0;return 0; }
SDL_MouseButtonFlags SDL_GetGlobalMouseState(float *x,float *y) { return SDL_GetMouseState(x,y); }
const char *SDL_GetBasePath(void) {
    static char path[128]; static std::once_flag once;
    std::call_once(once,[] {
#if defined(__PROSPERO__) && !defined(_WIN32)
        const char *roots[] = {"/data/fsaerecomp", "/app0/fsaerecomp", "/download0/root/fsaerecomp",
                               "/download0/fsaerecomp", "/temp0/fsaerecomp"};
        for (const char *root : roots) {
            if (std::strcmp(root, "/download0/root/fsaerecomp") == 0) mkdir("/download0/root", 0755);
            std::string line = std::string("cand=") + root + " mkdir=";
            if (mkdir(root, 0755) == 0 || errno == EEXIST) {
                line += "ok";
            } else {
                const int error = errno;
                line += "errno=" + std::string(std::strerror(error));
            }
            const std::string probe = std::string(root) + "/.sdl_write_test";
            if (FILE *f = std::fopen(probe.c_str(), "wb")) {
                line += " fopen=ok";
                std::fclose(f);
                std::remove(probe.c_str());
                basepath_probe_report += line + "\n";
                std::snprintf(path, sizeof(path), "%s/", root);
                return;
            }
            const int error = errno;
            line += " fopen=errno=" + std::string(std::strerror(error));
            basepath_probe_report += line + "\n";
        }
        basepath_probe_report += "none writable\n";
        std::snprintf(path, sizeof(path), "/download0/fsaerecomp/");
#else
        const char *roots[]={"/data/fsaerecomp","/download0/fsaerecomp"};
        for(int i=0;i<2;i++) {
#if defined(__PROSPERO__) && !defined(_WIN32)
            mkdir(roots[i],0755);
#endif
            std::string probe=std::string(roots[i])+"/.sdl_write_test";
            if(FILE *f=std::fopen(probe.c_str(),"wb")) { std::fclose(f);std::remove(probe.c_str());std::snprintf(path,sizeof(path),"%s/",roots[i]);return; }
        }
        std::snprintf(path,sizeof(path),"/download0/fsaerecomp/");
#endif
    });
    return path;
}
const char *ps5_shim_basepath_report(void) {
#ifdef __PROSPERO__
    (void)SDL_GetBasePath();
    return basepath_probe_report.c_str();
#else
    return "";
#endif
}
extern "C" void kq9e_ps5_set_window_size(int w,int h) {
    if (w>0) window.w=w;
    if (h>0) window.h=h;
}
void SDL_ShowOpenFileDialog(SDL_DialogFileCallback cb,void *ud,SDL_Window *,const SDL_DialogFileFilter *,int,const char *,bool) { set_error("file dialog not available on PS5");if(cb)cb(ud,nullptr,-1); }
void SDL_ShowSaveFileDialog(SDL_DialogFileCallback cb,void *ud,SDL_Window *,const SDL_DialogFileFilter *,int,const char *) { set_error("file dialog not available on PS5");if(cb)cb(ud,nullptr,-1); }
bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags,const char *title,const char *message,SDL_Window *) { SDL_Log("%s: %s",title?title:"",message?message:"");return true; }
bool SDL_OpenURL(const char *) { set_error("URL opening not available on PS5");return false; }
SDL_IOStream *SDL_IOFromConstMem(const void *,size_t) { return nullptr; }
SDL_Surface *SDL_LoadPNG_IO(SDL_IOStream *,bool) { set_error("PNG loading not available in PS5 shim");return nullptr; }
void SDL_DestroySurface(SDL_Surface *) {}
bool SDL_SavePNG(SDL_Surface *,const char *) { set_error("PNG saving not available in PS5 shim");return false; }
}
