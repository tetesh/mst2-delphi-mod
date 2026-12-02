/* Narrow installer helper. Handwritten libc ABI declarations, no QNX SDK.
 * Only known command forms are supported; unknown arguments fail closed.
 * Read/compare operations cap input at64MiB. No shell/system()/devices/network.
 * rmdir is the sole mutation: native rmdir removes only an empty directory.
 */
typedef unsigned long usize;
extern int open(const char *,int,...);
extern long read(int,void *,usize);
extern long write(int,const void *,usize);
extern int close(int);
extern int rmdir(const char *);
#define CAP (64UL*1024*1024)
static unsigned char buf[4096],other[4096];
static unsigned crc_table[256];
static int eq(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static usize length(const char*s){usize n=0;while(s[n])n++;return n;}
static int output(const void*p,usize n){const unsigned char*b=p;while(n){long k=write(1,b,n);if(k<=0)return 0;b+=k;n-=k;}return 1;}
static int text(const char*s){return output(s,length(s));}
static int number(usize n){char b[24];int i=24;do{b[--i]='0'+n%10;n/=10;}while(n);return output(b+i,24-i);}
static int value(const char*s,usize*out){usize n=0;if(!*s)return 0;while(*s){if(*s<'0'||*s>'9'||n>1000000)return 0;n=n*10+*s++-'0';}if(n>10000000)return 0;*out=n;return 1;}
static int error(void){const char*m="aa0879-util: unsupported arguments or I/O failure\n";write(2,m,length(m));return 2;}
static int pathpart(const char*p,int base){
 usize n=length(p),i;if(!n)return text(base?"\n":".\n")?0:2;
 while(n>1&&p[n-1]=='/')n--;
 if(base){i=n;while(i&&p[i-1]!='/')i--;if(n==1&&p[0]=='/')i=0;return output(p+i,n-i)&&text("\n")?0:2;}
 i=n;while(i&&p[i-1]!='/')i--;if(!i)return text(".\n")?0:2;
 while(i>1&&p[i-1]=='/')i--;return output(p,i)&&text("\n")?0:2;
}
static int crcfile(const char*p){
 unsigned crc=0;usize n=0,i,j,v;int fd=open(p,0);long k;int ok=1;
 if(fd<0)return error();
 for(i=0;i<256;i++){unsigned c=(unsigned)i<<24;for(j=0;j<8;j++)c=c&0x80000000U?(c<<1)^0x04c11db7U:c<<1;crc_table[i]=c;}
 while((k=read(fd,buf,sizeof(buf)))>0){n+=k;if(n>CAP){ok=0;break;}for(i=0;i<(usize)k;i++)crc=(crc<<8)^crc_table[((crc>>24)^buf[i])&255];}
 if(k<0)ok=0;if(close(fd))ok=0;if(!ok)return error();
 for(v=n;v;v>>=8)crc=(crc<<8)^crc_table[((crc>>24)^v)&255];crc=~crc;
 return number(crc)&&text(" ")&&number(n)&&text(" ")&&text(p)&&text("\n")?0:2;
}
/* Fill one block so unequal short-read boundaries do not mean unequal files. */
static long block(int fd,unsigned char*b){usize n=0;long k;while(n<4096){k=read(fd,b+n,4096-n);if(k<0)return -1;if(!k)break;n+=k;}return (long)n;}
static int compare(const char*a,const char*b){
 int x=open(a,0),y=open(b,0),result=0;usize total=0,i;long n,m;
 if(x<0||y<0){if(x>=0)close(x);if(y>=0)close(y);return error();}
 for(;;){n=block(x,buf);m=block(y,other);if(n<0||m<0){result=2;break;}total+=n;if(total>CAP){result=2;break;}if(n!=m){result=1;break;}for(i=0;i<(usize)n;i++)if(buf[i]!=other[i])break;if(i!=(usize)n){result=1;break;}if(!n)break;}
 if(close(x))result=2;if(close(y))result=2;return result;
}
static int stream(const char*mode,const char*arg,const char*path){
 int fd=path?open(path,0):0,ok=1;long k;usize n=0,i,out,lines=0,limit=0;unsigned char del=0;
 if(fd<0)return error();
 if(eq(mode,"head")||eq(mode,"tail")){if(!value(arg,&limit)||(eq(mode,"tail")&&!limit)){if(path)close(fd);return error();}}
 if(eq(mode,"tr")){if(eq(arg,"\\r"))del=13;else if(eq(arg," "))del=32;else{if(path)close(fd);return error();}}
 while((k=read(fd,buf,sizeof(buf)))>0){
  n+=k;if(n>CAP){ok=0;break;}out=0;
  for(i=0;i<(usize)k;i++){
   int keep=1;
   if(eq(mode,"head"))keep=lines<limit;
   else if(eq(mode,"tail"))keep=lines+1>=limit;
   else if(eq(mode,"tr"))keep=buf[i]!=del;
   else if(eq(mode,"wc"))keep=0;
   if(keep)buf[out++]=buf[i];
   if(buf[i]=='\n')lines++;
  }
  if(out&&!output(buf,out)){ok=0;break;}
  if(eq(mode,"head")&&lines>=limit)break;
 }
 if(k<0)ok=0;if(path&&close(fd))ok=0;
 if(!ok)return error();if(eq(mode,"wc"))return number(n)&&text("\n")?0:2;return 0;
}
int probe_main(int argc,char**argv,void*sp,void*karg){
 const char*c;(void)sp;(void)karg;if(argc<2)return error();c=argv[1];argc--;argv++;
 if(eq(c,"version")&&argc==1)return text("aa0879-util v1\n")?0:2;
 if(eq(c,"cksum")&&argc==2)return crcfile(argv[1]);
 if(eq(c,"cmp")&&argc==4&&eq(argv[1],"-s"))return compare(argv[2],argv[3]);
 if(eq(c,"rmdir")&&argc==2)return rmdir(argv[1])?error():0;
 if((eq(c,"basename")||eq(c,"dirname"))&&argc==2)return pathpart(argv[1],eq(c,"basename"));
 if(eq(c,"wc")&&argc==2&&eq(argv[1],"-c"))return stream(c,"",0);
 if(eq(c,"tr")&&argc==3&&eq(argv[1],"-d"))return stream(c,argv[2],0);
 if(eq(c,"head")&&argc>=2){if(eq(argv[1],"-1")&&argc<=3)return stream(c,"1",argc==3?argv[2]:0);if(argc>=3&&argc<=4&&eq(argv[1],"-n"))return stream(c,argv[2],argc==4?argv[3]:0);}
 if(eq(c,"tail")&&argc==4&&eq(argv[1],"-n")&&argv[2][0]=='+')return stream(c,argv[2]+1,argv[3]);
 return error();
}
#ifdef HOST_TEST
int main(int argc,char**argv){return probe_main(argc,argv,0,0);}
#endif
