#include "ts_rebase.h"
#define LIMIT33 8589934591ull
struct scan { unsigned long long first,max,previous,frame,last_pts;unsigned pcr,pts,dts,prev_seen; };
static unsigned long long read_pts(const unsigned char*p){return ((unsigned long long)(p[0]&14)<<29)|((unsigned long long)p[1]<<22)|((unsigned long long)(p[2]&254)<<14)|((unsigned long long)p[3]<<7)|(p[4]>>1);}
static unsigned long long read_pcr(const unsigned char*p){return ((unsigned long long)p[0]<<25)|((unsigned long long)p[1]<<17)|((unsigned long long)p[2]<<9)|((unsigned long long)p[3]<<1)|(p[4]>>7);}
static void write_pts(unsigned char*p,unsigned long long v){p[0]=(p[0]&241)|((v>>29)&14);p[1]=v>>22;p[2]=(p[2]&1)|((v>>14)&254);p[3]=v>>7;p[4]=(p[4]&1)|((v<<1)&254);}
static void write_pcr(unsigned char*p,unsigned long long v){p[0]=v>>25;p[1]=v>>17;p[2]=v>>9;p[3]=v>>1;p[4]=(p[4]&127)|((v<<7)&128);}
static void note(struct scan*s,unsigned long long v,unsigned in_prefix){if(v<s->first)s->first=v;if(v>s->max)s->max=v;if(in_prefix){if(!s->prev_seen||v>s->previous)s->previous=v;s->prev_seen=1;}}
/* Finite trial's terminal non-picture PES. Exact filler_data_rbsp followed by
 * end_of_stream_rbsp; no VCL, timestamps, extra NAL or trailing data allowed. */
static int terminal_pes(const unsigned char*q,unsigned left,unsigned afc,unsigned payload){
 if(afc!=1||payload!=4||left!=184||q[3]!=0xe0||q[4]!=0||q[5]!=178||q[6]!=128||q[7]!=0||q[8]!=0)return 0;
 if(q[9]||q[10]||q[11]||q[12]!=1||q[13]!=12)return 0;
 for(unsigned i=14;i<178;i++)if(q[i]!=255)return 0;
 return q[178]==128&&!q[179]&&!q[180]&&!q[181]&&q[182]==1&&q[183]==11;
}
/* Two passes use exactly the same validated positions. Pass zero proves every
 * field and the global overflow bound; pass one changes only clock bits. */
static int visit(unsigned char*b,unsigned size,unsigned submitted,struct scan*s,unsigned long long shift,unsigned mutate){
 unsigned remaining=0,pes_pid=65535,terminal=0;
 for(unsigned at=0;at<size;at+=188){unsigned char*p=b+at;unsigned afc=(p[3]>>4)&3,payload=4;
  if(p[0]!=0x47||(p[1]&128)||(p[3]&192)||!afc)return 0;
  if(afc&2){unsigned al=p[4];if(al>183)return 0;payload=5+al;
   if(al&&p[5]&16){if(al<7)return 0;unsigned char*q=p+6;unsigned ext=((q[4]&1)<<8)|q[5];if((q[4]&126)!=126||ext>299)return 0;
    unsigned long long v=read_pcr(q);if(mutate)write_pcr(q,v+shift);else{note(s,v,at<submitted);s->pcr++;}
   }
  }
  if(!(afc&1))continue;if(payload>=188)return 0;
  unsigned char*q=p+payload;unsigned left=188-payload,pid=((p[1]&31)<<8)|p[2];
  if(terminal&&pid==pes_pid)return 0;
  if(!(p[1]&64)){if(pid==pes_pid&&remaining)remaining=remaining>left?remaining-left:0;continue;}
  if(left<3||q[0]||q[1]||q[2]!=1){if(pid==pes_pid&&remaining)return 0;continue;}
  if(left<9||q[3]<0xe0||q[3]>0xef)return 0;
  unsigned length=(q[4]<<8)|q[5],flags=q[7]>>6,header=q[8];
  if(!length||length<3+header||(q[6]&192)!=128||9+header>left)return 0;
  if(remaining || terminal || (pes_pid!=65535&&pes_pid!=pid))return 0;
  if(!flags){if(!terminal_pes(q,left,afc,payload))return 0;pes_pid=pid;terminal=1;continue;}
  if((flags!=2&&flags!=3)||header<(flags==3?10u:5u))return 0;
  pes_pid=pid;remaining=6+length;remaining=remaining>left?remaining-left:0;
  unsigned count=flags==3?2:1;
  for(unsigned k=0;k<count;k++){unsigned char*t=q+9+5*k;unsigned tag=k?1:flags;
   if((t[0]>>4)!=tag||!(t[0]&1)||!(t[2]&1)||!(t[4]&1))return 0;
   unsigned long long v=read_pts(t);
   if(mutate)write_pts(t,v+shift);
   else{note(s,v,at<submitted);if(k)s->dts++;else{
     if(s->pts){if(v<=s->last_pts)return 0;unsigned long long d=v-s->last_pts;if(!s->frame||d<s->frame)s->frame=d;}
     s->last_pts=v;s->pts++;
   }}
  }
 }
 return remaining==0;
}
int ts_rebase_clip(unsigned char*b,unsigned size,unsigned submitted,unsigned elapsed,struct ts_rebase_result*r){
 if(!b||!r||!size||size%188||submitted>size||submitted%188)return 0;
 struct scan s={LIMIT33,0,0,0,0,0,0,0,0};
 if(!visit(b,size,submitted,&s,0,0)||!s.pcr||!s.pts||!s.frame)return 0;
 unsigned long long shift=(unsigned long long)elapsed*90ull;
 unsigned long long floor=s.prev_seen?s.previous-s.first+s.frame:s.frame;
 if(shift<floor)shift=floor;
 if(!shift||shift>LIMIT33||s.max>LIMIT33-shift)return 0;
 /* Validation above makes the mutation pass infallible for this unchanged
  * owned buffer. A failure never authorizes another pump submission. */
 if(!visit(b,size,submitted,&s,shift,1))return 0;
 r->shift90=shift;r->first90=s.first;r->previous_max90=s.previous;r->frame90=s.frame;
 r->pcr_count=s.pcr;r->pts_count=s.pts;r->dts_count=s.dts;return 1;
}
