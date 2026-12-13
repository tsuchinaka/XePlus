#!/usr/bin/env python3
"""Original/candidate priority update through real wait/rebind/set-index/unbind.
Runs a fixed donor only in private RAM; sleep, atomic, logging and destructor
leaves are modeled. No kernel or GPU execution."""
import argparse,ctypes as C,hashlib,subprocess,tempfile
from pathlib import Path
from native_macho import Image,address,put,get

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('accelerator',type=Path);p.add_argument('ioaccel',type=Path)
a=p.parse_args()
assert hashlib.sha256(a.accelerator.read_bytes()).hexdigest()=='6c8ab6cce50b9529679ee4fdf5b1c37d091677d945076f41cb4b7f8196c51449'
assert hashlib.sha256(a.ioaccel.read_bytes()).hexdigest()=='3c5b7a158dbfb5cc8f2884463317bfb3d6225ae8d1982615a23ed94cc2bde5ee'
r=Path(__file__).resolve().parents[1]
s=(r/'WhateverXe/kern_xe.cpp').read_text()
start=s.index('namespace {\nTGLPriorityBinding::Targets tglPriorityBindingTargets')
end=s.index('bool XE::processTGLAccelerator',start)
assert 'skuReady && installTGLPriorityBinding(patcher,index,address,size)' in s
code=r'''
#include <cstdint>
#include <cstddef>
#include <cstring>
#include "kern_tgl_priority_binding.hpp"
using mach_vm_address_t=uintptr_t;
struct KernelPatcher {
 enum class Error {NoError,Failed};
 int mode;Error error=Error::NoError;
 template<class T> T solveSymbol(size_t,const char *s,uintptr_t base,size_t) {
    struct Symbol {const char *name;unsigned off;};
    const Symbol symbols[]={
      {"__ZN17IGHardwareContext19updateSchedPriorityEh",0x7cb10},
      {"__ZN12IGScheduler56rebindEP17IGHardwareContexth",0x38a14},
      {"__ZN12IGScheduler517getNextStampIndexE10IGHwCsTypeh",0x38112},
      {"__ZN12IGScheduler56unbindEP17IGHardwareContext",0x38b46},
      {"__ZN12IGScheduler523updateSharedPrivateDataEP17IGHardwareContext",0x39602}};
    for(const auto &sym:symbols)if(!strcmp(sym.name,s))
      return static_cast<T>(base+sym.off+(mode==1?1:0));
    return 0;
 }
 void clearError(){error=Error::NoError;}
 Error getError(){return error;}
 void routeBlock(uintptr_t site,const uint8_t *bytes,size_t n){
   if(mode==2){error=Error::Failed;return;}
   memcpy(reinterpret_cast<void *>(site),bytes,n);
 }
};
'''+s[start:end]+r'''
extern "C" bool install(uintptr_t base,size_t size,int mode){
 KernelPatcher patcher{mode};return installTGLPriorityBinding(patcher,0,base,size);
}
'''
P,U,Q=C.c_void_p,C.c_uint32,C.c_uint64
im,io=Image(a.accelerator),Image(a.ioaccel)
calls={'wait':0,'block':0,'free':0}
def wait(*_):calls['wait']+=1;return 0
def block(*_):calls['block']+=1;return 0
def cas(old,new,ptr):
    v=C.c_uint64.from_address(ptr)
    if v.value!=old:return False
    v.value=new;return True
def free(*_):calls['free']+=1
# Exact donor's native base channel setter, not a modeled field store.
basevt=C.create_string_buffer(0x200);freevt=C.create_string_buffer(0x200)
put(basevt,0x138,io.ptr('__ZN15IOAccelChannel213setStampIndexEi'))
put(freevt,0xa0,im.callback(None,(P,),free))
im.link(bindings={
 '_OSCompareAndSwap64':im.callback(C.c_bool,(Q,Q,P),cas),
 '_assert_wait_timeout':im.callback(U,(P,U,U,U),wait),
 '_thread_block':im.callback(U,(P,),block),
 '_snprintf':im.callback(C.c_int,(P,C.c_size_t,P),lambda *_:0),
 '__ZTV19IOAccelFIFOChannel2':address(basevt),
 '__ZTV8OSObject':address(freevt)})
# The GOT slots are resolved to the synthetic vtables directly, as the
# native methods index them from the start of the base-class vtable.
assert get(im.mem,0xc8180,'Q')==address(basevt)
assert get(im.mem,0xc81e0,'Q')==address(freevt)
bind=im.function('__ZN12IGScheduler54bindE10IGHwCsTypeih',C.c_bool,P,U,U,C.c_uint8)
update=im.function('__ZN17IGHardwareContext19updateSchedPriorityEh',None,P,C.c_uint8)
getindex=im.function('__ZNK11IGAccelTask16getRCSStampIndexEh',U,P,C.c_uint8)
ringfree=im.function('__ZN20IGHardwareRingBuffer4freeEv',None,P)
first=(0,4,8,20);last=(3,7,19,23)
def buf(n):return C.create_string_buffer(n)
def case(old,request,idle,engine=0,mode=0,patched=False,retry=False):
    o,sched,stream,ctx,task,ch,ring,ev,evtvt=[buf(n) for n in (0x2000,0x1000,0x1d00,0xd0,0x400,0x200,0x900,0x200,0x200)]
    put(o,0x1250,address(sched));put(o,0x380,address(ev))
    put(o,0x1190,mode|0x20000000,'I') # skip native telemetry in channel setter
    put(ev,0,address(evtvt));put(evtvt,0x190,im.callback(C.c_bool,(P,P),lambda *_:True))
    put(sched,0,im.ptr('__ZTV12IGScheduler5')+16);put(sched,0x10,address(o))
    put(sched,0xca0+8*engine,address(stream))
    put(stream,0x10,address(o));put(stream,0x20,address(sched))
    put(ctx,0x50,address(o));put(ctx,0x58,address(task));put(ctx,0x60,int(not idle),'Q')
    put(ctx,0x6c,engine,'B');put(ctx,0x6e,1,'B');put(ctx,0x78,old,'B');put(ctx,0xb8,address(ch))
    put(task,0x10,address(o))
    for k in range(4):
        put(task,0x2b0+4*k,0xffffffff,'I')
        put(sched,0x5c4+384*k,first[k],'I')
    # SCI control starts with a valid native normal binding, then changes
    # only the admission flag to exercise the update's original early exit.
    put(o,0x1190,0x20000000,'I')
    idx=getindex(address(task),old) if engine==0 else 32
    assert idx==(first[old]+1 if engine==0 else 32)
    assert bind(address(sched),engine,idx,old)
    put(o,0x1190,mode|0x20000000,'I')
    put(ch,0,im.ptr('__ZTV18IGAccelFIFOChannel')+16);put(ch,0x18,address(o));put(ch,0x20,idx,'I');put(ch,0x130,address(ring))
    put(ring,0x10,address(o));put(ring,0x20,address(ctx));put(ring,0x38,idx,'I');put(ring,0x40,engine,'B')
    def count(pr,i):return get(sched,0x4c0+384*pr+4*i,'I')
    def bits(pr):return get(sched,0x480+384*pr,'Q')
    def st(i):return get(stream,0x280+4*i,'I')
    for k in calls:calls[k]=0
    update(address(ctx),request)
    new=get(ch,0x20);priority=get(ctx,0x78,'B')
    assert get(ring,0x38)==new
    moved=engine==0 and idle and request!=old and not mode
    timeout=engine==0 and not idle and request!=old and not mode
    expected=old if mode or (patched and timeout) else request
    assert priority==expected,(old,request,patched,priority,expected)
    assert calls['wait']==calls['block']==(25000 if timeout else 0),calls
    assert new==(first[request]+1 if moved else idx)
    if engine==0:
        assert count(old,idx)==(0 if moved else 1)
        if moved:assert count(request,new)==1 and bits(old)==0 and bits(request)==1<<new
        else:assert bits(old)==1<<idx
    assert st(new)==1
    if retry:
        assert timeout and engine==0 and not mode
        # The next legitimate request arrives after idle is reached. The
        # original falsely advertised success and suppresses this retry.
        put(ctx,0x60,0,'Q')
        update(address(ctx),request)
        new=get(ch,0x20)
        assert get(ring,0x38)==new and get(ctx,0x78,'B')==request
        assert calls['wait']==calls['block']==25000
        assert new==(first[request]+1 if patched else idx)
        assert count(old,idx)==(0 if patched else 1)
        if patched:
            assert count(request,new)==1 and bits(old)==0 and st(idx)==0 and st(new)==1
        priority=get(ctx,0x78,'B')
    # Return to normal mode before teardown of the synthetic SCI control;
    # all other cases execute the real free -> virtual unbind path unchanged.
    put(o,0x1190,0x20000000,'I')
    ringfree(address(ring));assert get(ring,0x38)==0xffffffff and calls['free']==1
    assert st(new)==0
    if engine==0 and timeout and not patched:
        assert count(old,idx)==1 and count(request,idx)==0xffffffff
        assert bits(old)==1<<idx
    else:
        assert all(count(pr,i)==0 for pr in range(4) for i in range(24))
        assert all(bits(pr)==0 for pr in range(4))
    return (old,request,idle,engine,mode,priority,new,calls['block'])

with tempfile.TemporaryDirectory(prefix='xe-priority-binding-') as d:
    d=Path(d);(d/'adapter.cpp').write_text(code)
    subprocess.run(['clang++','-arch','x86_64','-std=c++17','-O1','-dynamiclib','-I'+str(r/'WhateverXe'),str(d/'adapter.cpp'),'-o',str(d/'adapter.dylib')],check=True)
    lib=C.CDLL(str(d/'adapter.dylib'));lib.install.argtypes=[C.c_size_t,C.c_size_t,C.c_int];lib.install.restype=C.c_bool
    site=0x7cbe9;length=27;size=len(im.mem)
    original=bytes(im.mem[site:site+length]);epilogue=bytes(im.mem[site+length:site+length+5])
    for mode in (1,2):
        assert not lib.install(im.base,size,mode)
        assert im.mem[site:site+length]==original
    assert not lib.install(im.base,0xb00bf,0)
    # Independent byte corruption at every position of the guarded windows.
    windows=[(0x7cb10,0xf9),(0x38a14,0x131),(0x38b46,0x7e),(0x38112,0x99),(0x8350,0x40),(0x415ea,0x16),(0x41571,0x28),(0x39602,6),(0xb00a0,0x20)]
    mutations=0
    for start,length_ in windows:
        for i in range(start,start+length_):
            old=im.mem[i];im.mem[i]=old^1
            assert not lib.install(im.base,size,0),hex(i)
            im.mem[i]=old;mutations+=1
    assert im.mem[site:site+length]==original
    print('PASS exact installer guards:',mutations,'single-byte mismatches, symbol, size, route-failure')
    cases=[(old,request,idle,0,0) for old in range(4) for request in range(4) if old!=request for idle in (False,True)]
    cases += [(0,0,False,0,0),(0,1,False,2,0),(0,1,False,0,0x8000)]
    for patched in (False,True):
        if patched:
            assert lib.install(im.base,size,0)
            assert im.mem[site+length:site+length+5]==epilogue
        for c in cases:
            result=case(*c,patched=patched)
            print('PASS',('candidate' if patched else 'original'),result,flush=True)
        result=case(0,1,False,patched=patched,retry=True)
        print('PASS',('candidate' if patched else 'original'),'retry-after-idle',result,flush=True)
    print('PASS',(len(cases)+1)*2,'original/candidate lifecycle cases')
