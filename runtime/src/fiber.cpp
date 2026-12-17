#include "fiber.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>

#include <cstdint>
#include <cstring>

// Windows x64: our own context switch (as Boost.Context does it), so that a fiber's whole context lives on its own
// stack where rollback can copy it (OS fibers keep it to themselves). Saved on the switching fiber's stack: the
// callee-saved registers, xmm6-xmm15, MXCSR and the x87 control word, and the TIB's stack fields (base, limit,
// deallocation stack; stack probes and exception unwinding check them) and fiber data.
extern "C" void ntr_ctx_swap(void** from_sp, void* to_sp);
extern "C" void ntr_fiber_trampoline();
asm(R"(
    .text
    .globl ntr_ctx_swap
    .def ntr_ctx_swap; .scl 2; .type 32; .endef
ntr_ctx_swap:
    pushq %rbp
    pushq %rbx
    pushq %rdi
    pushq %rsi
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    subq $0xC8, %rsp
    movdqu %xmm6, 0x00(%rsp)
    movdqu %xmm7, 0x10(%rsp)
    movdqu %xmm8, 0x20(%rsp)
    movdqu %xmm9, 0x30(%rsp)
    movdqu %xmm10, 0x40(%rsp)
    movdqu %xmm11, 0x50(%rsp)
    movdqu %xmm12, 0x60(%rsp)
    movdqu %xmm13, 0x70(%rsp)
    movdqu %xmm14, 0x80(%rsp)
    movdqu %xmm15, 0x90(%rsp)
    stmxcsr 0xA0(%rsp)
    fnstcw 0xA4(%rsp)
    movq %gs:0x08, %rax
    movq %rax, 0xA8(%rsp)
    movq %gs:0x10, %rax
    movq %rax, 0xB0(%rsp)
    movq %gs:0x1478, %rax
    movq %rax, 0xB8(%rsp)
    movq %gs:0x20, %rax
    movq %rax, 0xC0(%rsp)
    movq %rsp, (%rcx)
    movq %rdx, %rsp
    movdqu 0x00(%rsp), %xmm6
    movdqu 0x10(%rsp), %xmm7
    movdqu 0x20(%rsp), %xmm8
    movdqu 0x30(%rsp), %xmm9
    movdqu 0x40(%rsp), %xmm10
    movdqu 0x50(%rsp), %xmm11
    movdqu 0x60(%rsp), %xmm12
    movdqu 0x70(%rsp), %xmm13
    movdqu 0x80(%rsp), %xmm14
    movdqu 0x90(%rsp), %xmm15
    ldmxcsr 0xA0(%rsp)
    fldcw 0xA4(%rsp)
    movq 0xA8(%rsp), %rax
    movq %rax, %gs:0x08
    movq 0xB0(%rsp), %rax
    movq %rax, %gs:0x10
    movq 0xB8(%rsp), %rax
    movq %rax, %gs:0x1478
    movq 0xC0(%rsp), %rax
    movq %rax, %gs:0x20
    addq $0xC8, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rsi
    popq %rdi
    popq %rbx
    popq %rbp
    ret

    .globl ntr_fiber_trampoline
    .def ntr_fiber_trampoline; .scl 2; .type 32; .endef
ntr_fiber_trampoline:
    movq %rbx, %rcx
    subq $0x28, %rsp
    call ntr_fiber_entry
    ud2
)");

namespace ntr {

struct Fiber {
    // Our switch
    void* sp = nullptr;      // saved stack pointer (while not running)
    uint8_t* stack = nullptr;  // VirtualAlloc'd, a guard page at the bottom
    std::size_t stack_size = 0;
    // OS fibers (NTR_OS_FIBERS=1)
    void* handle = nullptr;
    bool owns = false;
    bool converted_thread = false;
    FiberEntry entry = nullptr;
    void* arg = nullptr;
};

// Our switch is the default (it lets the runtime save and load fiber stacks, which rollback needs). NTR_FIBERS=os goes
// back to the OS fibers (no rollback) in case a machine has trouble with ours.
static bool os_fibers() {
    static const bool os = [] {
        char v[16] = {};
        return GetEnvironmentVariableA("NTR_FIBERS", v, sizeof v) > 0 && std::strcmp(v, "os") == 0;
    }();
    return os;
}

}  // namespace ntr

extern "C" void ntr_fiber_entry(ntr::Fiber* f) {
    f->entry(f->arg);
    std::abort();  // fiber entries never return
}

namespace ntr {

static void WINAPI fiber_trampoline(void* p) {
    Fiber* f = static_cast<Fiber*>(p);
    f->entry(f->arg);
    std::abort();  // fiber entries never return
}

Fiber* fiber_init_thread() {
    Fiber* f = new Fiber;
    if (os_fibers()) {
        f->handle = ConvertThreadToFiber(nullptr);
        f->converted_thread = f->handle != nullptr;
        if (!f->handle) f->handle = GetCurrentFiber();
    }
    return f;
}

Fiber* fiber_create(std::size_t stack_size, FiberEntry entry, void* arg) {
    Fiber* f = new Fiber;
    f->entry = entry;
    f->arg = arg;
    if (os_fibers()) {
        f->owns = true;
        f->handle = CreateFiberEx(64 * 1024, stack_size, FIBER_FLAG_FLOAT_SWITCH, fiber_trampoline, f);
        if (!f->handle) std::abort();
        return f;
    }
    const std::size_t guard = 4096;
    f->stack_size = stack_size;
    f->stack = static_cast<uint8_t*>(VirtualAlloc(nullptr, stack_size + guard, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!f->stack) std::abort();
    DWORD old;
    VirtualProtect(f->stack, guard, PAGE_NOACCESS, &old);  // overflow faults instead of corrupting
    uint8_t* top = f->stack + guard + stack_size;          // 16-aligned (VirtualAlloc gives 64 KB alignment)
    // The first switch to it "returns" into ntr_fiber_trampoline with rbx = the fiber (see ntr_ctx_swap's layout).
    uint8_t* sp = top - 280;
    std::memset(sp, 0, 280);
    uint32_t mxcsr = 0x1F80;
    uint16_t fcw = 0x027F;
    std::memcpy(sp + 0xA0, &mxcsr, 4);
    std::memcpy(sp + 0xA4, &fcw, 2);
    const uint64_t base = uint64_t(top), limit = uint64_t(f->stack + guard), dealloc = uint64_t(f->stack);
    uint64_t fiber_data = 0;
    asm volatile("movq %%gs:0x20, %0" : "=r"(fiber_data));
    std::memcpy(sp + 0xA8, &base, 8);
    std::memcpy(sp + 0xB0, &limit, 8);
    std::memcpy(sp + 0xB8, &dealloc, 8);
    std::memcpy(sp + 0xC0, &fiber_data, 8);
    const uint64_t self = uint64_t(f), ret = uint64_t(&ntr_fiber_trampoline);
    std::memcpy(sp + 0xC8 + 48, &self, 8);  // rbx
    std::memcpy(sp + 0xC8 + 64, &ret, 8);   // return address
    f->sp = sp;
    return f;
}

void fiber_switch(Fiber* from, Fiber* to) {
    if (os_fibers()) SwitchToFiber(to->handle);
    else ntr_ctx_swap(&from->sp, to->sp);
}

void fiber_destroy(Fiber* f) {
    if (f->owns) DeleteFiber(f->handle);
    if (f->converted_thread) ConvertFiberToThread();
    if (f->stack) VirtualFree(f->stack, 0, MEM_RELEASE);
    delete f;
}

bool fiber_images_supported() { return !os_fibers(); }

void fiber_save(const Fiber* f, FiberImage& out) {
    out.ctx.resize(sizeof f->sp);
    std::memcpy(out.ctx.data(), &f->sp, sizeof f->sp);
    if (!f->stack) {  // the thread's own stack: context only
        out.stack.clear();
        out.from = 0;
        return;
    }
    const uintptr_t lo = uintptr_t(f->stack) + 4096, hi = lo + f->stack_size;
    uintptr_t from = uintptr_t(f->sp);
    from = from > lo + 64 ? from - 64 : lo;
    out.from = from;
    out.stack.resize(hi - from);
    std::memcpy(out.stack.data(), reinterpret_cast<const void*>(from), hi - from);
}

void fiber_load(Fiber* f, const FiberImage& in) {
    std::memcpy(&f->sp, in.ctx.data(), sizeof f->sp);
    if (in.from) std::memcpy(reinterpret_cast<void*>(in.from), in.stack.data(), in.stack.size());
}

}  // namespace ntr

#elif defined(__PROSPERO__)
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" void ntr_ps5_ctx_swap(void** from_sp, void* to_sp);
extern "C" void ntr_ps5_fiber_trampoline();
extern "C" void ntr_ps5_fiber_entry(void* p);

asm(R"(
    .text
    .globl ntr_ps5_ctx_swap
ntr_ps5_ctx_swap:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

    .globl ntr_ps5_fiber_trampoline
ntr_ps5_fiber_trampoline:
    movq %rbx, %rdi
    call ntr_ps5_fiber_entry
    ud2
)");

namespace ntr {

struct Fiber {
    void* sp = nullptr;
    uint8_t* stack = nullptr;
    std::size_t stack_size = 0;
    FiberEntry entry = nullptr;
    void* arg = nullptr;
};

}  // namespace ntr

extern "C" void ntr_ps5_fiber_entry(void* p) {
    auto* f = static_cast<ntr::Fiber*>(p);
    f->entry(f->arg);
    std::abort();
}

namespace ntr {

Fiber* fiber_init_thread() { return new Fiber; }

Fiber* fiber_create(std::size_t stack_size, FiberEntry entry, void* arg) {
    Fiber* f = new Fiber;
    f->entry = entry;
    f->arg = arg;
    f->stack = static_cast<uint8_t*>(std::malloc(stack_size));
    if (!f->stack) std::abort();
    f->stack_size = stack_size;
    uint8_t* top = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(f->stack + stack_size) & ~uintptr_t(15));
    uint8_t* sp = top - 7 * 8;
    const uint64_t slots[7] = {
        0,                                           // r15
        0,                                           // r14
        0,                                           // r13
        0,                                           // r12
        reinterpret_cast<uintptr_t>(f),              // rbx
        0,                                           // rbp
        reinterpret_cast<uintptr_t>(&ntr_ps5_fiber_trampoline),
    };
    std::memcpy(sp, slots, sizeof(slots));
    f->sp = sp;
    return f;
}

void fiber_switch(Fiber* from, Fiber* to) { ntr_ps5_ctx_swap(&from->sp, to->sp); }

void fiber_destroy(Fiber* f) {
    std::free(f->stack);
    delete f;
}

bool fiber_images_supported() { return true; }

void fiber_save(const Fiber* f, FiberImage& out) {
    out.ctx.resize(sizeof f->sp);
    std::memcpy(out.ctx.data(), &f->sp, sizeof f->sp);
    if (!f->stack) {
        out.stack.clear();
        out.from = 0;
        return;
    }
    const uintptr_t lo = uintptr_t(f->stack), hi = lo + f->stack_size;
    const uintptr_t sp_val = uintptr_t(f->sp);
    const uintptr_t from = sp_val > lo + 256 ? sp_val - 256 : lo;
    out.from = from;
    out.stack.resize(hi - from);
    std::memcpy(out.stack.data(), reinterpret_cast<const void*>(from), hi - from);
}

void fiber_load(Fiber* f, const FiberImage& in) {
    std::memcpy(&f->sp, in.ctx.data(), sizeof f->sp);
    if (in.from) std::memcpy(reinterpret_cast<void*>(in.from), in.stack.data(), in.stack.size());
}

}  // namespace ntr

#else
#include <ucontext.h>

#include <cstdint>
#include <cstring>

namespace ntr {

struct Fiber {
    ucontext_t ctx{};
    void* stack = nullptr;
    std::size_t stack_size = 0;
    FiberEntry entry = nullptr;
    void* arg = nullptr;
};

static void fiber_trampoline(unsigned lo, unsigned hi) {
    Fiber* f = reinterpret_cast<Fiber*>((uintptr_t(hi) << 32) | uintptr_t(lo));
    f->entry(f->arg);
    std::abort();
}

Fiber* fiber_init_thread() { return new Fiber; }

Fiber* fiber_create(std::size_t stack_size, FiberEntry entry, void* arg) {
    Fiber* f = new Fiber;
    f->entry = entry;
    f->arg = arg;
    f->stack = std::malloc(stack_size);
    f->stack_size = stack_size;
    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = stack_size;
    f->ctx.uc_link = nullptr;
    uintptr_t p = reinterpret_cast<uintptr_t>(f);
    makecontext(&f->ctx, reinterpret_cast<void (*)()>(fiber_trampoline), 2, unsigned(p & 0xFFFFFFFFu), unsigned(p >> 32));
    return f;
}

void fiber_switch(Fiber* from, Fiber* to) { swapcontext(&from->ctx, &to->ctx); }

void fiber_destroy(Fiber* f) {
    std::free(f->stack);
    delete f;
}

static uintptr_t saved_sp(const ucontext_t& c) {
#if defined(__x86_64__)
#if defined(__FreeBSD__) || defined(__PROSPERO__)
    return uintptr_t(c.uc_mcontext.mc_rsp);
#else
    return uintptr_t(c.uc_mcontext.gregs[REG_RSP]);
#endif
#elif defined(__aarch64__)
    return uintptr_t(c.uc_mcontext.sp);
#else
    return 0;
#endif
}

bool fiber_images_supported() {
#if defined(__x86_64__) || defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

void fiber_save(const Fiber* f, FiberImage& out) {
    out.ctx.resize(sizeof f->ctx);
    std::memcpy(out.ctx.data(), &f->ctx, sizeof f->ctx);
    const uintptr_t lo = uintptr_t(f->stack), hi = lo + f->stack_size;
    uintptr_t from = saved_sp(f->ctx);
    from = from > lo + 256 ? from - 256 : lo;  // and the red zone below the stack pointer
    if (!f->stack || from >= hi) {  // the thread's own stack (not ours): context only
        out.stack.clear();
        out.from = 0;
        return;
    }
    out.from = from;
    out.stack.resize(hi - from);
    std::memcpy(out.stack.data(), reinterpret_cast<const void*>(from), hi - from);
}

void fiber_load(Fiber* f, const FiberImage& in) {
    std::memcpy(&f->ctx, in.ctx.data(), sizeof f->ctx);
    if (in.from) std::memcpy(reinterpret_cast<void*>(in.from), in.stack.data(), in.stack.size());
}

}  // namespace ntr
#endif
