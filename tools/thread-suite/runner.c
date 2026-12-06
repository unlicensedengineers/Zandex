// /bin/login of tools/run-thread-suite.sh: runs the thread test programs one
// after the other, copies what they print to the serial port, and counts their
// exit statuses. Freestanding, like the feature suite's runner.
#include "../os-testsuite/ostest.h"

static i64 run(const char* line){   // exit status, 1000 + signal is 128+signal anyway; -1: too long
    // The program and its arguments, split at spaces.
    static char words[1024]; static const char* av[32]; int ac=0; u64 w0=0;
    for(u64 i=0;line[i]&&w0<sizeof words-1&&ac<31;){
        while(line[i]==' ') i++;
        if(!line[i]) break;
        av[ac++]=&words[w0];
        while(line[i]&&line[i]!=' '&&w0<sizeof words-1) words[w0++]=line[i++];
        words[w0++]=0;
    }
    av[ac]=0;
    if(!ac) return -3;
    const char* path=av[0];
    u64 fds[2];
    if(SC1(N_PIPE,fds)!=0) return -2;
    i64 pid=SC0(N_FORK);
    if(pid==0){
        SC2(N_DUP2,fds[1],1); SC2(N_DUP2,fds[1],2);
        SC1(N_CLOSE,fds[0]);
#ifdef PROGRAM_ENV   /* a suite's own environment (the Chromium port's) */
        const char* ev[]={PROGRAM_ENV,0};
#else
        const char* ev[]={"PATH=/bin:/usr/bin","HOME=/tmp","LADYBIRD_SOURCE_DIR=/ladybird","FONTCONFIG_FILE=/usr/share/fontconfig/fonts.conf","SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt",0};
#endif
        SC3(N_EXEC,path,av,ev);
        SC1(N_EXIT,99); for(;;){}
    }
    SC1(N_CLOSE,fds[1]);
    static char buf[512];
    for(;;){
        i64 n=t_read(fds[0],buf,sizeof buf);
        if(n<=0) break;
        swn(buf,(u64)n);
    }
    SC1(N_CLOSE,fds[0]);
    int st=0; i64 w=SC3(N_WAIT,pid,&st,0);
    if(w!=pid) return -1;
    return (st&0x7f) ? 1000+(st&0x7f) : (st>>8)&0xff;   // died of a signal: 1000 + it
}

__attribute__((force_align_arg_pointer))
void _start(void){
    SC2(N_SIGNAL,SIG_PIPE,1);
    sw("\n[threads] BEGIN\n");
    static const char* programs[]={ PROGRAMS };
    for(u64 i=0;i<sizeof programs/sizeof programs[0];i++){
        section(programs[i]);
        i64 t0=SC0(N_GETTIME);
        i64 r=run(programs[i]);
        sw("  took "); sdec(SC0(N_GETTIME)-t0); sw(" ms\n");
        checkv(r==0,"exit status 0",r);
    }
    section("");
    SC1(N_SLEEP,2500);   // what was written reaches the disk (StorageSync runs every second)
    sw("\n[threads] SCORE pass="); sdec(g_pass); sw(" total="); sdec(g_total);
    sw(" fail="); sdec(g_total-g_pass); sw(" \n[threads] END\n");
    for(;;){ SC1(N_SLEEP,1000); }
}
