"""Exercise the actual contact handler with mock objects on the Linux CI runner only."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

source = Path(__file__).with_name("natrium-graphics-probe.m").read_text()
handler = source[source.index("struct contact {"):source.index("static int register_home(")]
test = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef void *CFTypeRef;
static struct home_state { int opened; } state={1}, *screen_state;
static int sends,children,masks[11],touches[11],held,last;
static void *screen_service=&state;
static void home_trace(unsigned s,unsigned v){ assert(s==32); last=v; }
static void *new_hand(void *a,uint64_t t,int k,int i,int id,int m,int b,double x,double y,
 double z,double p,double q,double w,int r,int touch,int options){
 assert(k==3 && t && r==touch && x>=0 && x<=1 && y>=0 && y<=1);
 held=touch; children=0; return &state;
}
static void *new_finger(void *a,uint64_t t,int i,int id,int m,double x,double y,
 double z,double p,double q,int r,int touch,int options){
 assert(i>=1 && i<=10 && id==i+1 && r==touch && p==touch);
 masks[i]=m; touches[i]=touch; return &masks[i];
}
#define mark_key(a,b,c) ((void)0)
#define CFRelease(a) ((void)0)
#define append_finger(a,b,c) (++children)
static int send_key(void *s,void *h){ assert(s==screen_service && h && children); sends++; return 1; }
""" + handler + r"""
int main(void){
 physical_touch(1,2,0,0,0);
 physical_touch(2,1,10,0,0);
 physical_touch(3,1,0,32000,65535);
 assert(!sends && last==21);
 screen_state=&state;
 physical_touch(4,3,0,32000,65535);
 assert(!sends);
 physical_touch(5,1,0,32000,65535);
 assert(sends==1 && held && masks[1]==0x803 && last==53);
 physical_touch(6,2,0,32000,33000);
 assert(masks[1]==0x804);
 physical_touch(7,1,9,32000,33000);
 assert(children==2 && masks[10]==3 && masks[1]==0x800);
 physical_touch(8,3,0,32000,33000);
 assert(children==2 && held && !touches[1] && touches[10]);
 physical_touch(9,3,9,32000,33000);
 assert(sends==5 && children==1 && !held);
 physical_touch(10,1,0,32000,33000);
 assert(masks[1]==3);
 state.opened=0;
 physical_touch(11,2,0,31000,33000);
 state.opened=1;
 physical_touch(12,3,0,31000,33000);
 assert(sends==6);
}
"""
with TemporaryDirectory() as temp:
    exe = Path(temp)/"test"
    subprocess.run(["cc","-std=c11","-Wall","-Werror","-x","c","-","-o",str(exe)],
                   input=test,text=True,check=True)
    subprocess.run([str(exe)],check=True)
    native = r"""
#include <cassert>
#include "natrium-hid-report.h"
int main(){
    NatContacts c={};
    NatHand h={};
    assert(!c.encode(h,1,1,2,0,0,0));
    assert(!c.encode(h,1,1,1,10,0,0));
    assert(c.encode(h,1,17,1,0,32000,65535)==236);
    assert(h.q.sender==17 && h.q.count==2 && h.digits[1].mask==0x803 && h.digits[1].y==65536);
    h={}; assert(c.encode(h,2,17,2,0,32000,22000)==236 && h.digits[1].mask==0x804);
    for(unsigned i=1;i<10;i++){
        h={};assert(c.encode(h,3,17,1,i,33000,30000)==28+104*(i+2));
        assert(h.digits[i+1].index==i+1 && h.digits[i+1].mask==3);
    }
    for(unsigned i=0;i<10;i++){
        h={};assert(c.encode(h,4,17,3,i,35000,22000)==28+104*(11-i));
        assert((h.digits[0].event.flags & 0x30000)==(i==9 ? 0u : 0x30000u));
    }
    assert(!c.encode(h,5,17,3,0,0,0));
}
"""
    subprocess.run(["c++","-std=c++17","-Wall","-Werror","-I",str(Path(__file__).parent),
                    "-x","c++","-","-o",str(exe)],input=native,text=True,check=True)
    subprocess.run([str(exe)],check=True)
