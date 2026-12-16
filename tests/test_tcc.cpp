#include "libtcc.h"
#include <cstring>
#include <iostream>

static int check(bool ok, const char* what) {
    if (!ok) std::cerr << "TCC smoke failed: " << what << '\n';
    return ok ? 0 : 1;
}

int main() {
    TCCState* state = tcc_new();
    if (!state) return check(false, "tcc_new");
    int result = 0;
    tcc_set_options(state, "-nostdlib -nostdinc");
    tcc_add_include_path(state, KQ9E_TCC_INCLUDE_DIR);
    result |= check(tcc_set_output_type(state, TCC_OUTPUT_MEMORY) == 0, "output type");
    result |= check(tcc_compile_string(state, "int add(int a,int b){return a+b;}") == 0, "compile add");
    result |= check(tcc_relocate(state) == 0, "relocate add");
    auto add = reinterpret_cast<int (*)(int, int)>(tcc_get_symbol(state, "add"));
    result |= check(add && add(2, 3) == 5, "call add");
    tcc_delete(state);

    state = tcc_new();
    if (!state) return result | check(false, "second tcc_new");
    tcc_set_options(state, "-nostdlib -nostdinc");
    tcc_add_include_path(state, KQ9E_TCC_INCLUDE_DIR);
    result |= check(tcc_set_output_type(state, TCC_OUTPUT_MEMORY) == 0, "second output type");
    result |= check(tcc_add_symbol(state, "host_memcpy", reinterpret_cast<void*>(std::memcpy)) == 0, "add host symbol");
    result |= check(tcc_add_symbol(state, "memset", reinterpret_cast<void*>(std::memset)) == 0, "add memset");
    result |= check(tcc_compile_string(state,
        "extern void *host_memcpy(void*,const void*,unsigned long);"
        "int copy_check(void){char a[4]={0};host_memcpy(a,\"abc\",4);"
        "return a[0]=='a'&&a[1]=='b'&&a[2]=='c'&&a[3]==0;}") == 0, "compile host call");
    result |= check(tcc_relocate(state) == 0, "relocate host call");
    auto copy_check = reinterpret_cast<int (*)()>(tcc_get_symbol(state, "copy_check"));
    result |= check(copy_check && copy_check() == 1, "call host symbol");
    tcc_delete(state);
    return result;
}
