/* Link declarations only. Never deploy this stub library. */
int open(const char*p,int f,...){return -1;}
long read(int f,void*p,unsigned long n){return -1;}
long write(int f,const void*p,unsigned long n){return -1;}
int close(int f){return -1;}
int rmdir(const char*p){return -1;}
void _exit(int s){for(;;){}}
