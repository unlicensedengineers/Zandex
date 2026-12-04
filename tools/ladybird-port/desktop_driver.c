// /bin/login of the Ladybird desktop test (run-desktop.sh): starts the desktop,
// then the browser on URL, whose output goes to the serial log.
//
// With -DSOUND=1 (run-sound-suite.sh) it first sets audio-manager's latency to
// 70 ms (QEMU's HDA reads ahead in bursts, tools/run-audio-suite.sh) and the
// master volume to 100 %, and once the browser has ended restarts the machine:
// QEMU runs with -no-reboot and "-action shutdown=poweroff", so it exits by
// itself, which is what writes the captured WAV's header.
#include "../os-testsuite/ostest.h"

#ifndef URL
#define URL "about:newtab"
#endif

// -DEXTRA_ENV='"NAME=value"' adds one variable (INSTANTOS_MSE_PREFER_H264=1: YouTube's H.264 path without a GPU).
#ifdef EXTRA_ENV
static const char* ev[]={"HOME=/root","PATH=/bin:/usr/bin",EXTRA_ENV,0};
#else
static const char* ev[]={"HOME=/root","PATH=/bin:/usr/bin",0};
#endif

#ifdef SOUND
enum { N_REBOOT = 153, REBOOT_RESTART = 0 };

// Runs a program with its output on the serial log; its exit status.
static int run_logged(const char* const* av){
    u64 fds[2];
    SC1(N_PIPE,fds);
    i64 child=SC0(N_FORK);
    if(child==0){
        SC2(N_DUP2,fds[1],1); SC2(N_DUP2,fds[1],2);
        SC3(N_EXEC,av[0],av,ev);
        SC1(N_EXIT,99); for(;;){}
    }
    SC1(N_CLOSE,fds[1]);
    static char buf[256];
    for(;;){
        i64 n=t_read(fds[0],buf,sizeof buf);
        if(n<=0) break;
        swn(buf,(u64)n);
    }
    SC1(N_CLOSE,fds[0]);
    int st=0; SC3(N_WAIT,child,&st,0);
    return (st&0x7f)?1000+(st&0x7f):(st>>8)&0xff;
}
#endif

__attribute__((force_align_arg_pointer)) void _start(void){
    sw("\n[lbtest] BEGIN\n");
#ifdef SOUND
    {
        // audio-manager is a boot service: give it a moment to be up.
        const char* lat[]={"/bin/audioctl","latency","70",0};
        int st=1;
        for(int i=0;i<50&&st!=0;i++){ st=run_logged(lat); if(st!=0) msleep(100); }
        const char* vol[]={"/bin/audioctl","volume","100",0};
        int vst=run_logged(vol);
        sw(st==0&&vst==0?"[lbtest] audio-manager set\n":"[lbtest] FAIL audioctl\n");
    }
#endif
    const char* cv[]={"/bin/graphics-compositor",0};
    i64 pid=SC3(N_SPAWN,cv[0],cv,ev);
    sw(pid>0?"[lbtest] compositor started\n":"[lbtest] FAIL compositor\n");
    msleep(5000);
#ifdef EXTRA_ARG
    const char* bv[]={"/Apps/Ladybird/ladybird.app",EXTRA_ARG,URL,0};
#else
    const char* bv[]={"/Apps/Ladybird/ladybird.app",URL,0};
#endif
    u64 fds[2];
    SC1(N_PIPE,fds);
    i64 child=SC0(N_FORK);
    if(child==0){
        SC2(N_DUP2,fds[1],1); SC2(N_DUP2,fds[1],2);
        SC3(N_EXEC,bv[0],bv,ev);
        SC1(N_EXIT,99); for(;;){}
    }
    sw("[lbtest] browser started\n");
    // What memory is in use, every two seconds of its first minute.
    if(SC0(N_FORK)==0){
        SC1(N_CLOSE,fds[0]); SC1(N_CLOSE,fds[1]);
        for(int i=0;i<30;i++){
            struct { char os[10],user[32],cpu[64],total[8],used[8]; u8 v[3]; u64 build; } info;
            SC1(0,&info); info.used[7]=0;
            sw("[lbtest] t="); sdec(i*2); sw(" used MiB="); sw(info.used); sw("\n");
            msleep(2000);
        }
        SC1(N_EXIT,0); for(;;){}
    }
    SC1(N_CLOSE,fds[1]);
    static char buf[512];
    for(;;){
        i64 n=t_read(fds[0],buf,sizeof buf);
        if(n<=0) break;
        swn(buf,(u64)n);
    }
    int st=0; SC3(N_WAIT,child,&st,0);
    sw("[lbtest] browser ended "); sdec((st&0x7f)?1000+(st&0x7f):(st>>8)&0xff); sw("\n");
#ifdef SOUND
    {
        // audio-manager's state now: no stream may be left.
        const char* state[]={"/bin/audioctl",0};
        run_logged(state);
        msleep(500);
        sw("[lbtest] restarting\n");
        SC1(N_REBOOT,REBOOT_RESTART);
        sw("[lbtest] Reboot returned\n");
    }
#endif
    for(;;) msleep(1000);
}
