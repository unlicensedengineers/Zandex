// /bin/login of tools/run-audio-suite.sh: plays the test signals of
// /bin/audio-test one after the other (QEMU records them into a WAV that
// tools/audio-suite/analyze.py checks on the host), checks each play's report
// line, and checks the HDA driver's log lines. Then it restarts the machine:
// the suite boots QEMU with -no-reboot and "-action shutdown=poweroff", so QEMU
// exits by itself and finishes the WAV's header (a kill would leave it unsized,
// and on Windows lose what stdio still buffered). Freestanding, like the
// feature suite's runner.
#include "../os-testsuite/ostest.h"

enum { N_REBOOT = 153, REBOOT_RESTART = 0 };

static char g_out[4096];   // what the last program printed (the start of it)
static u64 g_outLen;

// Starts a program (words split at spaces) with its output into a pipe;
// its pid, with the pipe's read end in *fd; < 0 when it could not start.
static i64 spawn(const char* line,u64* fd){
    static char words[256]; static const char* av[8]; int ac=0; u64 w0=0;
    for(u64 i=0;line[i]&&w0<sizeof words-1&&ac<7;){
        while(line[i]==' ') i++;
        if(!line[i]) break;
        av[ac++]=&words[w0];
        while(line[i]&&line[i]!=' '&&w0<sizeof words-1) words[w0++]=line[i++];
        words[w0++]=0;
    }
    av[ac]=0;
    if(!ac) return -3;
    u64 fds[2];
    if(SC1(N_PIPE,fds)!=0) return -2;
    i64 pid=SC0(N_FORK);
    if(pid==0){
        SC2(N_DUP2,fds[1],1); SC2(N_DUP2,fds[1],2);
        SC1(N_CLOSE,fds[0]);
        const char* ev[]={"PATH=/bin:/usr/bin","HOME=/tmp",0};
        SC3(N_EXEC,av[0],av,ev);
        SC1(N_EXIT,99); for(;;){}
    }
    SC1(N_CLOSE,fds[1]);
    *fd=fds[0];
    return pid;
}

// Copies what a spawned program prints to the serial log (the start of it
// into g_out) until it exits; its exit status, 1000 + signal when it died of
// one.
static i64 collect(i64 pid,u64 fd){
    g_outLen=0;
    static char buf[512];
    for(;;){
        i64 n=t_read(fd,buf,sizeof buf);
        if(n<=0) break;
        swn(buf,(u64)n);
        for(i64 i=0;i<n&&g_outLen<sizeof g_out-1;i++) g_out[g_outLen++]=buf[i];
    }
    g_out[g_outLen]=0;
    SC1(N_CLOSE,fd);
    int st=0; i64 w=SC3(N_WAIT,pid,&st,0);
    if(w!=pid) return -1;
    return (st&0x7f) ? 1000+(st&0x7f) : (st>>8)&0xff;
}

static i64 run(const char* line){   // exit status; 1000 + signal when it died of one; < 0: not run
    u64 fd=0;
    i64 pid=spawn(line,&fd);
    if(pid<0) return pid;
    return collect(pid,fd);
}

// The decimal number right after `key` in s, or -1.
static i64 number_after(const char* s,u64 n,const char* key){
    u64 kn=slen(key);
    for(u64 i=0;i+kn<=n;i++){
        if(smemcmp(s+i,key,kn)!=0) continue;
        u64 j=i+kn; i64 v=0; int digits=0;
        while(j<n&&s[j]>='0'&&s[j]<='9'){ v=v*10+(s[j]-'0'); j++; digits++; }
        return digits?v:-1;
    }
    return -1;
}

struct Play { const char* mode; i64 frames; i64 signalMs; };
// What audio-test passes for each mode: 100 ms of zeros on both sides of the
// signal, at 48000 frames a second (audio-test.c).
static const struct Play kPlays[]={
    {"tone",    (100+1000+100)*48, 1000},
    {"stereo",  (100+1200+100)*48, 1200},
    {"sweep",   (100+2000+100)*48, 2000},
    {"counter", (100+5000+100)*48, 5000},
    {"levels",  (100+1900+100)*48, 1900},
};

static void play(const struct Play* p){
    char cmd[64]; u64 k=0;
    const char* pre="/bin/audio-test ";
    for(u64 i=0;pre[i];i++) cmd[k++]=pre[i];
    for(u64 i=0;p->mode[i]&&k<sizeof cmd-1;i++) cmd[k++]=p->mode[i];
    cmd[k]=0;
    sw("-- "); sw(cmd); sw("\n");
    i64 t0=SC0(N_GETTIME);
    i64 r=run(cmd);
    sw("  took "); sdec(SC0(N_GETTIME)-t0); sw(" ms\n");
    checkv(r==0,p->mode,r);
    // "audio-test: <mode> played <frames> frames in <ms> ms, <irqs> interrupts, <wakes> wakes, <underruns> underruns"
    char key[48]; k=0;
    const char* a="audio-test: ";
    for(u64 i=0;a[i];i++) key[k++]=a[i];
    for(u64 i=0;p->mode[i]&&k<20;i++) key[k++]=p->mode[i];
    const char* b=" played ";
    for(u64 i=0;b[i];i++) key[k++]=b[i];
    key[k]=0;
    i64 frames=number_after(g_out,g_outLen,key);
    i64 ms=number_after(g_out,g_outLen," frames in ");
    i64 irqs=number_after(g_out,g_outLen," ms, ");
    i64 wakes=number_after(g_out,g_outLen," interrupts, ");
    i64 underruns=number_after(g_out,g_outLen," wakes, ");
    check(frames>=0&&ms>=0&&irqs>=0&&wakes>=0&&underruns>=0,"report line");
    // Frames replaced by stale data after an underrun are not counted.
    checkv(frames==p->frames,"every frame played",frames);
    // One interrupt per 10 ms period the DMA crossed (the PCM plus the 40 ms
    // tail); the writer also wakes every 20 ms on its own, so a dead or
    // stuck interrupt would otherwise go unnoticed.
    i64 periods=(p->frames*4+4*1920)/1920;
    checkv(irqs>=periods*9/10,"an interrupt per period",irqs);
    // ...and those interrupts woke the writer (the driver's flag, the shared
    // context and the kernel's wake), not just the driver's counter.
    checkv(wakes>=irqs*9/10,"interrupts wake the writer",wakes);
    checkv(underruns==0,"no underruns",underruns);
    // The DMA is paced by the device's clock, so the play cannot be much
    // shorter than the signal (a driver that loses its place may race ahead).
    checkv(ms>=p->signalMs*9/10,"paced like the signal (ms)",ms);
}

struct Stream { const char* mode; i64 frames; int underrun; };
// Through the Audio syscall: every frame and no underrun, except
// stream-underrun, whose writer stops for 300 ms and must be caught.
static const struct Stream kStreams[]={
    {"stream-counter",   (100+3000+100)*48, 0},
    {"stream-volume 37", (100+1000+100)*48, 0},
    {"stream-mute",      (100+1000+100)*48, 0},
    {"stream-underrun",  -1,                1},
};

static void stream(const struct Stream* p){
    char cmd[64]; u64 k=0;
    const char* pre="/bin/audio-test ";
    for(u64 i=0;pre[i];i++) cmd[k++]=pre[i];
    for(u64 i=0;p->mode[i]&&k<sizeof cmd-1;i++) cmd[k++]=p->mode[i];
    cmd[k]=0;
    sw("-- "); sw(cmd); sw("\n");
    i64 r=run(cmd);
    checkv(r==0,p->mode,r);
    // "audio-test: <mode> played <frames> frames in <ms> ms, <periods> periods, <underruns> underruns"
    i64 frames=number_after(g_out,g_outLen," played ");
    i64 ms=number_after(g_out,g_outLen," frames in ");
    i64 periods=number_after(g_out,g_outLen," ms, ");
    i64 underruns=number_after(g_out,g_outLen," periods, ");
    check(frames>=0&&ms>=0&&periods>=0&&underruns>=0,"stream report line");
    if(p->underrun){
        checkv(underruns>=1,"the stalled writer underran",underruns);
        return;
    }
    checkv(frames==p->frames,"every frame played",frames);
    // One period interrupt per 10 ms the DMA ran (the PCM plus the 40 ms tail).
    checkv(periods>=(p->frames*4+4*1920)/1920*9/10,"an interrupt per period",periods);
    checkv(underruns==0,"no underruns",underruns);
}

#if AUDIO_HOTPLUG || AUDIO_SWITCH
static char g_klog[128*1024];

// Waits up to `ms` for `text` in the kernel log; whether it came.
static int wait_klog(const char* text,i64 ms){
    for(i64 waited=0;;waited+=100){
        i64 n=SC2(N_KERNELLOG,g_klog,sizeof g_klog);
        if(n>0&&contains(g_klog,(u64)n,text)) return 1;
        if(waited>=ms) return 0;
        msleep(100);
    }
}
#endif

#if AUDIO_SWITCH
// The "switch" configuration: QEMU's HDA (snd0) and usb-audio (snd1) at once.
// audio-manager starts on the USB one (auto), `audioctl device N` moves the
// output, also under a playing stream, and `audioctl device auto` brings it
// back; run-audio-suite.sh checks each capture got sound.

// The slot of the `audioctl devices` line holding `text` (-1: none); whether
// that line also holds `mark`.
static i64 slot_of(const char* text,const char* mark,int* marked){
    for(u64 start=0;start<g_outLen;){
        u64 end=start;
        while(end<g_outLen&&g_out[end]!='\n') end++;
        if(contains(g_out+start,end-start,text)){
            i64 v=0; u64 i=start;
            if(i>=end||g_out[i]<'0'||g_out[i]>'9') return -1;
            while(i<end&&g_out[i]>='0'&&g_out[i]<='9') v=v*10+(g_out[i++]-'0');
            *marked=contains(g_out+start,end-start,mark);
            return v;
        }
        start=end+1;
    }
    return -1;
}

// pre + v + post into cmd.
static void cmd_with(char* cmd,const char* pre,i64 v,const char* post){
    u64 k=0;
    for(u64 j=0;pre[j];j++) cmd[k++]=pre[j];
    char d[24]; int dn=0;
    do{ d[dn++]=(char)('0'+v%10); v/=10; }while(v);
    while(dn) cmd[k++]=d[--dn];
    for(u64 j=0;post[j];j++) cmd[k++]=post[j];
    cmd[k]=0;
}

static void devswitch(void){
    section("device switch");
    // This runs right after boot: wait until audio-manager answers.
    i64 up=-1;
    for(int i=0;i<100&&up!=0;i++){ up=run("/bin/audioctl"); if(up!=0) msleep(100); }
    checkv(up==0,"audio-manager is up",up);
    checkv(run("/bin/audioctl latency 70")==0&&contains(g_out,g_outLen,"latency 70 ms"),"latency set",-1);
    run("/bin/audioctl volume 100");
    sw("-- /bin/audioctl devices\n");
    checkv(run("/bin/audioctl devices")==0,"audioctl devices",-1);
    int usbAuto=0,hdaMarked=0;
    i64 usb=slot_of("QEMU USB Audio (usb-audio)","*auto",&usbAuto);
    i64 hda=slot_of("QEMU HDA) (hda)","*",&hdaMarked);
    checkv(usb>=0,"the USB device is listed",usb);
    checkv(hda>=0,"the HDA device is listed",hda);
    check(usbAuto&&!hdaMarked,"auto chose the USB device");
    if(usb<0||hda<0) return;

    sw("-- /bin/play /lib/audio-suite/mgr-tone48.wav (auto: USB)\n");
    checkv(run("/bin/play /lib/audio-suite/mgr-tone48.wav")==0,"play on the USB device",-1);
    run("/bin/audioctl");
    check(contains(g_out,g_outLen,": QEMU USB Audio (auto)"),"audioctl: output USB (auto)");

    char cmd[96];
    cmd_with(cmd,"/bin/audioctl device ",hda,"");
    sw("-- "); sw(cmd); sw("\n");
    checkv(run(cmd)==0,"switch to the HDA device",-1);
    check(contains(g_out,g_outLen,"QEMU HDA)\n"),"audioctl: output HDA (chosen)");
    sw("-- /bin/play /lib/audio-suite/mgr-tone48.wav (HDA)\n");
    checkv(run("/bin/play /lib/audio-suite/mgr-tone48.wav")==0,"play on the HDA device",-1);

    // Moved under a playing stream: it plays on, on the other device.
    sw("-- /bin/play mgr-counter.wav, switched to auto (USB) after 1 s\n");
    u64 fd=0;
    i64 pid=spawn("/bin/play /lib/audio-suite/mgr-counter.wav",&fd);
    msleep(1000);
    checkv(run("/bin/audioctl device auto")==0,"switch to auto mid-stream",-1);
    check(contains(g_out,g_outLen,": QEMU USB Audio (auto)"),"audioctl: output USB (auto) again");
    checkv(collect(pid,fd)==0,"the play survived the switch",-1);

    checkv(run("/bin/audioctl device 7")==1&&contains(g_out,g_outLen,"no such device"),"a missing device is refused",-1);

    msleep(2500);   // idle: the device goes back
    i64 n=SC2(N_KERNELLOG,g_klog,sizeof g_klog);
    if(n<0) n=0;
    cmd_with(cmd,"[audio.manager] device ",usb," open: QEMU USB Audio, 48000 Hz 2 ch");
    check(contains(g_klog,(u64)n,cmd),"[audio.manager] USB opened");
    cmd_with(cmd,"[audio.manager] device ",hda," open: ");
    check(contains(g_klog,(u64)n,cmd)&&contains(g_klog,(u64)n," (QEMU HDA), 48000 Hz 2 ch"),"[audio.manager] HDA opened");
    check(contains(g_klog,(u64)n," closed (switched), 0 underruns"),"[audio.manager] closed on the switch");
    check(contains(g_klog,(u64)n,"[audio.manager] output: auto, QEMU USB Audio"),"[audio.manager] back to auto");
    check(contains(g_klog,(u64)n," closed (idle), 0 underruns"),"[audio.manager] idle, no device underruns");
    check(!contains(g_klog,(u64)n,": TD error "),"[usb-audio] no TD errors");
}
#endif

#if AUDIO_HOTPLUG
// The "usbplug" configuration: QEMU's usb-audio pulled out (QMP device_del,
// tools/audio-suite/hotplug.py, when the marker below reaches the serial log)
// while a stream plays, then plugged back in.
static void hotplug(void){
    section("usb hot-plug");
    run("/bin/audio-test info");
    check(contains(g_out,g_outLen,"audio-test: device usb-audio, 48000 Hz"),"the headset is there");
    check(wait_klog("[audio] device 0 (usb-audio: QEMU USB Audio) registered",0),"[audio] registered");

    // A stream playing when the device goes must end (not hang), with ENODEV.
    sw("-- /bin/audio-test stream-counter 30, unplugged after 1 s\n");
    u64 fd=0;
    i64 pid=spawn("/bin/audio-test stream-counter 30",&fd);
    msleep(1000);
    sw("[audio] HOTPLUG unplug\n");
    i64 t0=SC0(N_GETTIME);
    check(wait_klog("[audio] device 0 (usb-audio: QEMU USB Audio) is gone",10000),"[audio] the device is gone");
    check(wait_klog("[usb-audio] QEMU USB Audio: gone from port",0),"[usb-audio] gone from its port");
    i64 st=collect(pid,fd);
    i64 took=SC0(N_GETTIME)-t0;
    sw("  the play ended "); sdec(took); sw(" ms after the unplug\n");
    checkv(st!=0&&contains(g_out,g_outLen,"stream-counter failed: "),"the play failed when its device went",st);
    checkv(took<10000,"...within 10 s",took);
    checkv(run("/bin/audio-test info")!=0,"no device while unplugged",-1);

    sw("[audio] HOTPLUG replug\n");
    check(wait_klog("[audio] device 0 (usb-audio: QEMU USB Audio) is back",15000),"[audio] the same slot is back");
    // A fresh usb-audio is at its 240/255 again: the top step for unity.
    checkv(run("/bin/audio-test volume max")==0,"volume max after the replug",-1);
    // The capture: QEMU starts the WAV again with the new device's voice (or
    // keeps the old part); analyze.py --usb-hotplug checks its last segment.
    sw("-- /bin/audio-test counter 2\n");
    i64 r=run("/bin/audio-test counter 2");
    checkv(r==0,"counter after the replug",r);
    i64 frames=number_after(g_out,g_outLen,"audio-test: counter played ");
    checkv(frames==(100+2000+100)*48,"every frame played after the replug",frames);
    i64 n=SC2(N_KERNELLOG,g_klog,sizeof g_klog);
    if(n<0) n=0;
    check(!contains(g_klog,(u64)n,": TD error "),"[usb-audio] no TD errors");
    check(!contains(g_klog,(u64)n,"restarting the stream"),"[usb-audio] no stream restarts");
}
#endif

__attribute__((force_align_arg_pointer))
void _start(void){
    SC2(N_SIGNAL,SIG_PIPE,1);
    sw("\n[audio] BEGIN\n");
#if AUDIO_HOTPLUG || AUDIO_SWITCH
#if AUDIO_HOTPLUG
    hotplug();
#else
    devswitch();
#endif
    section("");
    sw("\n[audio] SCORE pass="); sdec(g_pass); sw(" total="); sdec(g_total);
    sw(" fail="); sdec(g_total-g_pass); sw(" \n");
    SC1(N_SLEEP,500);
    SC1(N_REBOOT,REBOOT_RESTART);
    for(;;){ SC1(N_SLEEP,1000); }
#endif
    section("audio");

#if AUDIO_USB
    // QEMU's usb-audio (the "usb" configuration) plays at unity gain only at
    // its feature unit's top step (its 0 dB is 240/255), and every bit-exact
    // check needs unity: put the hardware volume there first.
    sw("-- /bin/audio-test volume max\n");
    checkv(run("/bin/audio-test volume max")==0,"USB: volume max",-1);
    check(contains(g_out,g_outLen,"audio-test: usb-audio volume step 255 of 256"),"USB: volume at the top step");
#endif
    sw("-- /bin/audio-test info\n");
    i64 r=run("/bin/audio-test info");
    checkv(r==0,"info",r);
    check(contains(g_out,g_outLen,"audio-test: device ")&&contains(g_out,g_outLen,", 48000 Hz, 2 ch, 16-bit, period 1920 B x 8"),
          "info line");

    for(u64 i=0;i<sizeof kPlays/sizeof kPlays[0];i++) play(&kPlays[i]);

    // Step 4: the Audio syscall, as audio-manager uses it (the ring mapped
    // into the program). QEMU's DAC: 75 steps, 0 dB at 74, a mute bit.
    run("/bin/audio-test info");
#if AUDIO_USB
    // QEMU's usb-audio: volume -127.99..+8 dB in 136/256 dB, set to its top above.
    check(contains(g_out,g_outLen,"usb-audio volume 256 steps of 0.53 dB, 0 dB at 240, now 255; jacks: none"),
          "Audio info: volume range and jacks");
#else
    check(contains(g_out,g_outLen,"hda volume 75 steps of 1.00 dB, 0 dB at 74, now 74; jacks: none"),
          "Audio info: volume range and jacks");
#endif
    for(u64 i=0;i<sizeof kStreams/sizeof kStreams[0];i++) stream(&kStreams[i]);

    // Step 5: audio-manager. It took the device only now (the plays above
    // had it to themselves). The WAVs come from tools/audio-suite/make_wavs.py.
    section("audio-manager");
    checkv(run("/bin/audioctl")==0,"audioctl",-1);
    check(contains(g_out,g_outLen,"audioctl: master 50%, device idle, 0 streams"),"audio-manager idle at 50%");
    // QEMU's controller reads ~21 ms ahead and in bursts: 70 ms ahead keeps
    // WHPX's scheduling hiccups from underrunning (real HDA: 30 ms).
    run("/bin/audioctl latency 70");
    check(contains(g_out,g_outLen,"latency 70 ms"),"latency set");
    run("/bin/audioctl volume 100");
    check(contains(g_out,g_outLen,"master 100%"),"master volume set");
    static const char* const kPlayed[]={"/lib/audio-suite/mgr-counter.wav","/lib/audio-suite/mgr-tone44.wav"};
    for(u64 i=0;i<2;i++){
        char cmd[96]; u64 k=0;
        const char* pre="/bin/play ";
        for(u64 j=0;pre[j];j++) cmd[k++]=pre[j];
        for(u64 j=0;kPlayed[i][j];j++) cmd[k++]=kPlayed[i][j];
        cmd[k]=0;
        sw("-- "); sw(cmd); sw("\n");
        checkv(run(cmd)==0,kPlayed[i],-1);
        check(contains(g_out,g_outLen," 0 underruns"),"no stream underruns");
    }
    // Two programs at once: their sum (left 440 Hz s16 48 kHz, right 880 Hz
    // float 44.1 kHz).
    sw("-- two plays at once\n");
    u64 fa=0,fb=0;
    i64 pa=spawn("/bin/play /lib/audio-suite/mgr-left.wav",&fa);
    i64 pb=spawn("/bin/play /lib/audio-suite/mgr-right.wav",&fb);
    checkv(collect(pa,fa)==0,"play left",-1);
    checkv(collect(pb,fb)==0,"play right",-1);
    sw("-- /bin/play -v 0.5 /lib/audio-suite/mgr-tone48.wav\n");
    checkv(run("/bin/play -v 0.5 /lib/audio-suite/mgr-tone48.wav")==0,"stream volume 0.5",-1);
    run("/bin/audioctl volume 50");
    sw("-- /bin/play /lib/audio-suite/mgr-tone48.wav (master 50%)\n");
    checkv(run("/bin/play /lib/audio-suite/mgr-tone48.wav")==0,"master 50%",-1);
    // Muted from here: what follows leaves nothing in the capture.
    run("/bin/audioctl mute on");
    check(contains(g_out,g_outLen,"master 50% muted"),"master mute");
    checkv(run("/bin/play /lib/audio-suite/mgr-tone48.wav")==0,"play while muted",-1);
    // A client that dies mid-stream is dropped within a second.
    sw("-- a play killed after 300 ms\n");
    u64 fk=0;
    i64 pk=spawn("/bin/play /lib/audio-suite/mgr-counter.wav",&fk);
    msleep(300);
    SC2(N_KILL,pk,9);
    checkv(collect(pk,fk)==1009,"killed play",-1);
    msleep(1500);
    run("/bin/audioctl");
    check(contains(g_out,g_outLen,", 0 streams"),"the dead client's stream is gone");
    // Idle for 2 s: the device goes back (AudioTest could use it again).
    msleep(2500);
    run("/bin/audioctl");
    check(contains(g_out,g_outLen,"device idle"),"audio-manager released the device");
    run("/bin/audioctl mute off");
    {
        static char mlog[128*1024];
        i64 mn=SC2(N_KERNELLOG,mlog,sizeof mlog);
        if(mn<0) mn=0;
#if AUDIO_USB
        check(contains(mlog,(u64)mn,"[audio.manager] ready: output 0 QEMU USB Audio (usb-audio)"),"[audio.manager] ready");
        check(contains(mlog,(u64)mn,"(the client exited)"),"[audio.manager] dropped the dead client");
        check(contains(mlog,(u64)mn,"[audio.manager] device 0 closed (idle), 0 underruns"),"[audio.manager] no device underruns");
#else
        check(contains(mlog,(u64)mn,"[audio.manager] ready: output 0 ")&&contains(mlog,(u64)mn,"QEMU HDA) (hda), master"),"[audio.manager] ready");
        check(contains(mlog,(u64)mn,"(the client exited)"),"[audio.manager] dropped the dead client");
        check(contains(mlog,(u64)mn,"[audio.manager] device 0 closed (idle), 0 underruns"),"[audio.manager] no device underruns");
#endif
    }

    // The driver's own account (the kernel log ring, as dmesg reads it).
    static char klog[128*1024];
    i64 n=SC2(N_KERNELLOG,klog,sizeof klog);
    checkv(n>0,"kernel log",n);
    if(n<0) n=0;
#if AUDIO_USB
    // The USB Audio Class driver's account (src/drivers/usb/xhci.cpp) of
    // QEMU's usb-audio: terminal 1 -> feature unit 2 -> speaker 3, one
    // stereo 48 kHz alternate setting on an isochronous OUT endpoint.
    check(contains(klog,(u64)n,"[usb-audio] device 0x46f4:0x0002"),"[usb-audio] device found");
    check(contains(klog,(u64)n,"[usb-audio] playback path: input terminal 1 -> feature unit 2 -> output terminal 3 (speaker)"),
          "[usb-audio] playback path");
    check(contains(klog,(u64)n,"[usb-audio] streaming interface 1 alt 1: PCM type 1, 2 ch, 2-byte subframes, 16 bits, 48000 Hz"),
          "[usb-audio] alt setting");
    check(contains(klog,(u64)n,"[usb-audio]   endpoint 0x01 out, isochronous, 192 B x1 every 1000 us (bInterval 1), sync synchronous"),
          "[usb-audio] endpoint");
    check(contains(klog,(u64)n,"[usb-audio] volume: feature unit 2 channel 1"),"[usb-audio] volume");
    check(contains(klog,(u64)n,"[usb-audio] QEMU USB Audio (serial "),"[usb-audio] product string");
    check(contains(klog,(u64)n,"[audio] device 0 (usb-audio: QEMU USB Audio) registered"),"[audio] device registered");
    check(contains(klog,(u64)n,"[usb-audio] QEMU USB Audio: open 48000 Hz 2 ch, interface 1 alt 1"),"[usb-audio] open");
    check(!contains(klog,(u64)n,": TD error "),"[usb-audio] no TD errors");
    check(!contains(klog,(u64)n,"restarting the stream"),"[usb-audio] no stream restarts");
    check(contains(klog,(u64)n,"[audio] stream opened on usb-audio"),"[audio] stream opened");
#else
    check(contains(klog,(u64)n,"[hda] interrupt: msi"),"[hda] interrupt: msi");
    check(contains(klog,(u64)n,"[hda] output: pin"),"[hda] output: pin");
    check(contains(klog,(u64)n,"[audio] device "),"[audio] device registered");
    check(contains(klog,(u64)n,"[audio] stream opened on hda"),"[audio] stream opened");
#endif
    check(contains(klog,(u64)n,"[audio] underrun 1: "),"[audio] underrun logged");
    check(contains(klog,(u64)n,"[audio] stream closed: 0 underruns"),"[audio] stream closed");

    section("");
    sw("\n[audio] SCORE pass="); sdec(g_pass); sw(" total="); sdec(g_total);
    sw(" fail="); sdec(g_total-g_pass); sw(" \n");
    // No END marker: the harness waits for QEMU to exit, which the restart
    // below makes it do once the audio has been written.
    SC1(N_SLEEP,500);
    i64 rb=SC1(N_REBOOT,REBOOT_RESTART);
    sw("[audio] Reboot returned "); sdec(rb); sw("\n");
    for(;;){ SC1(N_SLEEP,1000); }
}
