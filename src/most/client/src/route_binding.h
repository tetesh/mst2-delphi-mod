#ifndef AAV_ROUTE_BINDING_H
#define AAV_ROUTE_BINDING_H
/* Worker-only ownership of ONE pinned app107 connection slot. Endpoint and
 * session validation belong to the caller. Published coids must stay alive
 * until all possible native senders quiesce (conservatively: process exit). */
enum rb_result {RB_REFUSED=-1,RB_LOCK_FAILED=-2,RB_CONFLICT=-3,
 RB_BOUND=1,RB_RESTORED=2,RB_UNOWNED=3,RB_BASE_PRESENT=4};
struct rb_state {unsigned old_coid,new_coid,owned,published;};
struct rb_io {int(*lock)(void*);void(*unlock)(void*);unsigned(*read)(void*);
 int(*cas)(void*,unsigned,unsigned);void*ctx;};
static int rb_bind(struct rb_state*s,const struct rb_io*io,unsigned old_pid,
                   unsigned child_pid,unsigned old_coid,unsigned new_coid){
 if(!s||!io||!io->lock||!io->unlock||!io->read||!io->cas||s->published||
    !old_pid||!child_pid||old_pid==child_pid||!old_coid||!new_coid||
    old_coid==new_coid||old_coid>0x7fffffffu||new_coid>0x7fffffffu)return RB_REFUSED;
 if(!io->lock(io->ctx))return RB_LOCK_FAILED;
 int ok=io->read(io->ctx)==old_coid&&io->cas(io->ctx,old_coid,new_coid);
 if(ok){s->old_coid=old_coid;s->new_coid=new_coid;s->owned=1;s->published=1;}
 io->unlock(io->ctx);return ok?RB_BOUND:RB_CONFLICT;
}
/* Caller has verified the retained base and the private connection of the
 * same live client. The private connection can be new or still valid. */
static inline int rb_recover_route(struct rb_state *s, const struct rb_io *io,
                                   unsigned displaced, unsigned replacement)
{
 if (!s || !io || !io->lock || !io->unlock || !io->read || !io->cas ||
     !s->published || !s->old_coid || !displaced || s->new_coid != displaced ||
     !replacement || replacement == s->old_coid ||
     replacement > 0x7fffffffu)
  return RB_REFUSED;
 if (!io->lock(io->ctx)) return RB_LOCK_FAILED;
 unsigned present = io->read(io->ctx);
 int ok = (present == 0 || present == s->old_coid) && io->cas(io->ctx,present,replacement);
 if (ok) {
  s->new_coid = replacement;
  s->owned = 1;
 }
 io->unlock(io->ctx);
 return ok ? RB_BOUND : RB_CONFLICT;
}
static int rb_restore(struct rb_state*s,const struct rb_io*io){
 if(!s||!io||!io->lock||!io->unlock||!io->read||!io->cas)return RB_REFUSED;
 if(!s->owned)return RB_UNOWNED;
 if(!io->lock(io->ctx))return RB_LOCK_FAILED;
 int ok=io->read(io->ctx)==s->new_coid&&io->cas(io->ctx,s->new_coid,s->old_coid);
 s->owned=0;io->unlock(io->ctx);return ok?RB_RESTORED:RB_CONFLICT;
}
/* An external recovery may have restored the same proven base route.
 * Confirm the slot under the usual lock without changing any connection. */
static inline int rb_confirm_base(struct rb_state*s,const struct rb_io*io){
 if(!s||!io||!io->lock||!io->unlock||!io->read||!s->published||!s->old_coid)
  return RB_REFUSED;
 if(!io->lock(io->ctx))return RB_LOCK_FAILED;
 int ok=io->read(io->ctx)==s->old_coid;
 if(ok)s->owned=0;
 io->unlock(io->ctx);return ok?RB_BASE_PRESENT:RB_CONFLICT;
}
#endif
