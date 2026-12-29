/* Keeps a short list of problems in memory and adds it to a text file on the SD card.
 * Nothing is written when nothing went wrong. Starts over once the file passes 64 KB. */
#ifndef PROBLEM_LOG_H
#define PROBLEM_LOG_H
#define PROBLEM_FILE "sd:/apps/skynet-turbo-ftp-v02/error-log.txt"
static char problem_text[4096];static volatile unsigned problem_len,problem_dropped;
static mutex_t problem_lock=LWP_MUTEX_NULL;static u64 problem_start;static bool problem_header;
static void problem_init(void){LWP_MutexInit(&problem_lock,false);problem_start=gettime();}
void turbo_problem(const char *fmt,...){
    char line[200];va_list ap;va_start(ap,fmt);vsnprintf(line,sizeof line,fmt,ap);va_end(ap);
    LWP_MutexLock(problem_lock);
    unsigned room=sizeof problem_text-problem_len;
    int n=snprintf(problem_text+problem_len,room,"  %u s: %s\n",(unsigned)ticks_to_secs(gettime()-problem_start),line);
    if(n>0&&(unsigned)n<room)problem_len+=n;else{problem_text[problem_len]=0;++problem_dropped;}
    LWP_MutexUnlock(problem_lock);
}
/* Call only from a thread that may use the SD card. */
static void problem_save(void){
    static char copy[sizeof problem_text];
    if(!problem_len||!sd_ok)return;
    LWP_MutexLock(problem_lock);
    unsigned n=problem_len,lost=problem_dropped;memcpy(copy,problem_text,n);problem_len=problem_dropped=0;
    LWP_MutexUnlock(problem_lock);
    struct stat st;bool fresh=stat(PROBLEM_FILE,&st)!=0||st.st_size>64*1024;
    FILE *f=fopen(PROBLEM_FILE,fresh?"w":"a");if(!f)return;
    if(!problem_header){
        time_t now=time(NULL);struct tm *t=localtime(&now);char when[32]="";
        if(t)strftime(when,sizeof when,"%Y-%m-%d %H:%M",t);
        fprintf(f,"\nWii Turbo FTP " TURBO_VERSION ", Wii clock %s\n",when);problem_header=true;
    }
    fwrite(copy,1,n,f);if(lost)fprintf(f,"  (%u more not kept)\n",lost);
    fclose(f);
}
#endif
