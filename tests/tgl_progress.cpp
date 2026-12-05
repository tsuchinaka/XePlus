#include "kern_tgl_progress.hpp"
#include <cassert>
int main() {
 using namespace TGLProgress;
 assert(NativeIterationLimit==0x61a8);
 assert(IterationLimitSiteOffset==0xbd); // entry 0x37f7e -> limit cmp 0x3803b
 assert(EventTimeoutBudgetNs==200000000ULL);
 const uint64_t start=1000, budget=EventTimeoutBudgetNs;
 assert(decide(1, 2, start, start)==Decision::Progress);
 assert(decide(0xfffffffeU, 1, start, start+budget)==Decision::Progress);
 assert(decide(5, 5, start, start)==Decision::Wait);
 assert(decide(5, 4, start, start+budget-1)==Decision::Wait);
 assert(decide(5, 5, start, start+budget-1)==Decision::Wait);
 assert(decide(5, 5, start, start+budget)==Decision::GiveUp);
 assert(decide(5, 5, 0, budget)==Decision::Wait);
 assert(decide(5, 5, start, start-1)==Decision::Wait);
 assert(callerIsEventTimeout(0x15f92, 0x15f22, 0x16120));
 assert(!callerIsEventTimeout(0x15f21, 0x15f22, 0x16120));
 assert(!callerIsEventTimeout(0x16120, 0x15f22, 0x16120));
 assert(!callerIsEventTimeout(0x15f92, 0, 0x16120));
 assert(!callerIsEventTimeout(0x15f92, 0x15f22, 0x15f22));
}
