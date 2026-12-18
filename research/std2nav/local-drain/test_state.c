#include "most_drain_state.h"
#include <assert.h>
#include <stdio.h>
#define CHECK(req1,req2,before,after,rem,fault,to,conn,busy,allow,known,expected) \
 most_drain_can_ack(req1,req2,before,after,rem,fault,to,conn,busy,allow,known,expected)
int main(void)
{
 assert(CHECK(1,1,479400,479400,0,0,1,1,0,255,1,479400));
 assert(!CHECK(0,0,0,0,0,0,1,1,0,255,1,479400));
 assert(!CHECK(1,2,479400,479400,0,0,1,1,0,255,1,479400));
 assert(!CHECK(1,1,6392,12784,0,0,1,1,0,255,1,479400));
 assert(!CHECK(1,1,479400,479400,1,0,1,1,0,255,1,479400));
 assert(!CHECK(1,1,479400,479400,0,1,1,1,0,255,1,479400));
 assert(!CHECK(1,1,479400,479400,0,0,0,1,0,255,1,479400));
 assert(!CHECK(1,1,479400,479400,0,0,1,0,0,255,1,479400));
 assert(!CHECK(1,1,479400,479400,0,0,1,1,1,255,1,479400));
 assert(!CHECK(1,1,479400,479400,0,0,1,1,0,0,1,479400));
 assert(!CHECK(1,1,479400,479400,0,0,1,1,0,255,1,479588));
 assert(!CHECK(1,1,479400,479400,0,0,1,1,0,255,0,479400));
 assert(CHECK(1,1,128,128,0,0,1,1,0,255,1,128));
 puts("13 independent drain predicates passed");
}
