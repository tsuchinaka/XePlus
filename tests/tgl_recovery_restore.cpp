#include "kern_tgl_recovery.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>
using namespace TGLRecovery;

namespace {
unsigned resumes, submits, waits, increments;
bool resetOK=true, timedOut=false;
bool reset(void *,void *) { return resetOK; }
void resume(void *) { ++resumes; }
void increment(void *,int index) { assert(index==17); ++increments; }
void submit(void *) { ++submits; }
bool wait(void *,uint32_t *value,uint32_t target,uint32_t us) {
	assert(us==1000000); *value=timedOut ? target-1 : target; ++waits; return timedOut;
}
const StampOps stamps {submit,wait};
alignas(16) uint8_t channel[0x180], ring[0x100], context[0xD0], affected[0x180], owner[0x1300];
alignas(16) uint8_t scheduler[0x200], events[0x10], ringVT[0x200], schedulerVT[0x200], eventsVT[0x200];

void arm(uint8_t engine, bool present) {
	std::memset(channel,0,sizeof(channel));
	std::memset(ring,0,sizeof(ring));
	std::memset(affected,0,sizeof(affected));
	std::memset(owner,0,sizeof(owner));
	field<void *>(channel,0x130)=ring;
	field<void *>(channel,0x18)=owner;
	field<void *>(ring,0)=ringVT;
	field<void *>(ring,0x20)=context;
	field<uint8_t>(ring,0x40)=engine;
	field<void *>(context,0xB8)=present ? affected : nullptr;
	field<uint32_t>(affected,0x20)=17;
	field<void *>(owner,0x1250)=scheduler;
	field<void *>(owner,0x380)=events;
	field<void *>(scheduler,0)=schedulerVT;
	field<void *>(events,0)=eventsVT;
	field<decltype(&reset)>(ringVT,0x168)=reset;
	field<decltype(&resume)>(schedulerVT,0x180)=resume;
	field<decltype(&increment)>(eventsVT,0x1D8)=increment;
	resumes=submits=waits=increments=0;
}
}

int main() {
	assert(rcsLostStamp(true,0,true));
	assert(!rcsLostStamp(false,0,true));
	assert(!rcsLostStamp(true,2,true));
	assert(!rcsLostStamp(true,0,false));
	assert(!rcsLostStamp(true,1,true));

	resetOK=true; timedOut=false;
	// No MMIO bar. Donor still stamps engine 0 after resetOK.
	arm(0,true);
	auto lost=resetAndResume(channel,stamps);
	assert(resumes==1 && increments==1 && submits==1 && waits==1);
	assert(lost.resetOK && lost.engine==0 && lost.stamp==StampStatus::Complete);

	// Failed reset does not stamp and does not resume twice.
	resetOK=false;
	arm(0,true);
	auto failed=resetAndResume(channel,stamps);
	assert(resumes==1 && submits==0 && waits==0 && failed.stamp==StampStatus::NotRun);
	assert(field<uint32_t>(affected,0x17C)==1);

	// No affected context: nothing to stamp.
	resetOK=true;
	arm(0,false);
	auto none=resetAndResume(channel,stamps);
	assert(resumes==1 && submits==0 && none.stamp==StampStatus::NotRun);

	// Timeout accounts one failure and returns. No retry resume.
	resetOK=true; timedOut=true;
	arm(0,true);
	auto expired=resetAndResume(channel,stamps);
	assert(resumes==1 && submits==1 && waits==1 && expired.stamp==StampStatus::TimedOut);
	assert(field<uint32_t>(affected,0x17C)==1);
}
