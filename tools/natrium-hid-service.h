/* Physical TD4722B7 only. No external method accepts user-supplied input. */
#undef enqueue
#include <IOKit/IOSharedDataQueue.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <libkern/c++/OSArray.h>
#include <kern/clock.h>
#include "natrium-hid-report.h"
extern "C" void hakios_tl(const char *, ...) __printflike(1, 2);
extern "C" void NatriumHIDStart(void);
extern "C" void NatriumHIDPost(unsigned, unsigned, unsigned, unsigned);

class NatriumHIDClient;
class IOHIDEventService : public IOService {
	OSDeclareDefaultStructors(IOHIDEventService);
public:
	IOLock *guard;
	NatriumHIDClient *reader;
	bool touch;
	bool configure(bool);
};
OSDefineMetaClassAndStructors(IOHIDEventService,IOService);

class NatriumHIDClient : public IOUserClient {
	OSDeclareDefaultStructors(NatriumHIDClient);
public:
	IOHIDEventService *device;
	IOSharedDataQueue *queue;
	mach_port_t port;
	bool active, closed, keyDown;
	unsigned traces;
	NatContacts contacts;
	NatHand frame;
	struct Motion {
		unsigned startY, accepted;
		bool bottom, rose, failed;
	} motion[10];
	bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) APPLE_KEXT_OVERRIDE {
		if (type!=0x65737563 || !IOUserClient::initWithTask(task,security,type,properties)) return false;
		OSObject *access=copyClientEntitlement(task,"com.apple.hid.system.user-access-service");
		bool allowed=access==kOSBooleanTrue;
		OSSafeReleaseNULL(access);
		hakios_tl("NatHID access=%u\n",(unsigned)allowed);
		if (!allowed) return false;
		queue=IOSharedDataQueue::withCapacity(16384);
		return queue!=nullptr;
	}
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE {
		IOHIDEventService *d=OSDynamicCast(IOHIDEventService,provider);
		if (!d || !IOUserClient::start(provider)) return false;
		d->retain();
		device=d;
		return true;
	}
	IOReturn clientMemoryForType(UInt32 type, IOOptionBits *opts, IOMemoryDescriptor **mem) APPLE_KEXT_OVERRIDE {
		if (!device || type || !mem || !opts) return kIOReturnBadArgument;
		*opts=0;
		*mem=queue->getMemoryDescriptor();
		hakios_tl("NatHID map touch=%u success=%u\n",(unsigned)device->touch,(unsigned)(*mem!=nullptr));
		return *mem ? kIOReturnSuccess : kIOReturnNoMemory;
	}
	IOReturn registerNotificationPort(mach_port_t next, UInt32 type, io_user_reference_t) APPLE_KEXT_OVERRIDE {
		if (!device || type) return kIOReturnBadArgument;
		IOLockLock(device->guard);
		if (closed) { IOLockUnlock(device->guard); return kIOReturnNotOpen; }
		mach_port_t old=port;
		port=next;
		queue->setNotificationPort(next);
		IOLockUnlock(device->guard);
		if (old) releaseNotificationPort(old);
		hakios_tl("NatHID port touch=%u installed=%u\n",(unsigned)device->touch,(unsigned)(next!=nullptr));
		return kIOReturnSuccess;
	}
	IOReturn externalMethod(uint32_t selector,IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *,OSObject *,void *) APPLE_KEXT_OVERRIDE {
		if (!device || !args) return kIOReturnBadArgument;
		if (selector>1) return kIOReturnUnsupported;
		if (args->scalarInputCount!=1 || args->structureInputSize || args->structureInputDescriptor ||
		    args->scalarOutputCount || args->structureOutputSize || args->structureOutputDescriptor)
			return kIOReturnBadArgument;
		IOLockLock(device->guard);
		IOReturn rc=kIOReturnSuccess;
		if (closed) rc=kIOReturnNotOpen;
		else if (selector==0) {
			if (device->reader && device->reader!=this) rc=kIOReturnExclusiveAccess;
			else { device->reader=this; active=true; }
		} else detachReader();
		IOLockUnlock(device->guard);
		hakios_tl("NatHID method touch=%u selector=%u rc=%x\n",(unsigned)device->touch,selector,(unsigned)rc);
		return rc;
	}
	void detachReader() {
		if (device->reader==this) device->reader=nullptr;
		active=false; keyDown=false; contacts={}; bzero(motion,sizeof(motion));
	}
	void disconnect() {
		if (!device) return;
		IOLockLock(device->guard);
		closed=true;
		detachReader();
		IOLockUnlock(device->guard);
	}
	IOReturn clientClose() APPLE_KEXT_OVERRIDE {
		disconnect();
		if (!isInactive()) terminate();
		return kIOReturnSuccess;
	}
	void stop(IOService *provider) APPLE_KEXT_OVERRIDE {
		disconnect();
		IOUserClient::stop(provider);
	}
	void free() APPLE_KEXT_OVERRIDE {
		disconnect();
		if (queue) queue->setNotificationPort(nullptr);
		if (port) releaseNotificationPort(port);
		OSSafeReleaseNULL(queue);
		OSSafeReleaseNULL(device);
		IOUserClient::free();
	}
};
OSDefineMetaClassAndStructors(NatriumHIDClient,IOUserClient);

bool IOHIDEventService::configure(bool screen) {
	guard=IOLockAlloc();
	if (!guard) return false;
	touch=screen;
	unsigned page=screen?13:12, usage=screen?4:1;
	OSDictionary *pair=OSDictionary::withCapacity(2);
	OSArray *pairs=OSArray::withCapacity(1);
	OSNumber *pg=OSNumber::withNumber(page,32), *use=OSNumber::withNumber(usage,32);
	bool ok=pair && pairs && pg && use && pair->setObject("DeviceUsagePage",pg) &&
	    pair->setObject("DeviceUsage",use) && pairs->setObject(pair) &&
	    setProperty("DeviceUsagePairs",pairs) && setProperty("PrimaryUsagePage",pg) &&
	    setProperty("PrimaryUsage",use) && setProperty("DeviceUsagePage",pg) && setProperty("DeviceUsage",use);
	OSSafeReleaseNULL(pg); OSSafeReleaseNULL(use); OSSafeReleaseNULL(pair); OSSafeReleaseNULL(pairs);
	return ok && setProperty(kIOUserClientClassKey,"NatriumHIDClient") &&
	    setProperty("HIDServiceSupport",kOSBooleanTrue) &&
	    setProperty("Built-In",kOSBooleanTrue) && setProperty("Transport","I2C") &&
	    setProperty("Manufacturer","Synaptics") && setProperty("Product",screen?"Natrium Touch":"Natrium Home") &&
	    setProperty("VendorID",0x06cb,32) && setProperty("ProductID",screen?1:2,32) &&
	    setProperty("QueueSize",16384,32) && (!screen || setProperty("DisplayIntegrated",kOSBooleanTrue));
}

static IOHIDEventService *natHID[2];
extern "C" void NatriumHIDStart(void) {
	IOService *platform=IOService::getPlatform();
	if (!platform) return;
	for (unsigned i=0;i<2;i++) {
		if (natHID[i]) continue;
		IOHIDEventService *s=OSTypeAlloc(IOHIDEventService);
		if (!s) continue;
		if (!s->init() || !s->configure(i==0) || !s->attach(platform)) {
			if (s->guard) IOLockFree(s->guard);
			s->release(); continue;
		}
		s->setName(i ? "NatriumHome" : "NatriumTouch");
		if (!s->start(platform)) {
			s->detach(platform); IOLockFree(s->guard); s->release(); continue;
		}
		natHID[i]=s;
		s->registerService();
		hakios_tl("NatHID published touch=%u\n",(unsigned)s->touch);
	}
}

extern "C" void NatriumHIDPost(unsigned type,unsigned slot,unsigned x,unsigned y) {
	if (!type || type>5 || (type>=4 && slot!=4)) return;
	IOHIDEventService *d=natHID[type>=4 ? 1 : 0];
	if (!d) return;
	uint64_t now=mach_absolute_time(), sender=d->getRegistryEntryID();
	IOLockLock(d->guard);
	NatriumHIDClient *c=d->reader;
	if (c && c->active && c->port) {
		bool ok=false;
		unsigned n=0;
		if (type<4) {
			NatHand &report=c->frame;
			bzero(&report,sizeof(report));
			n=c->contacts.encode(report,now,sender,type,slot,x,y);
			if (n) {
				ok=c->queue->enqueue(&report,n);
				/* Only aggregate the physical stream. No coordinates in logs
				 * and no alteration of edge flags, timing or positions. */
				NatriumHIDClient::Motion &m=c->motion[slot];
				if (type==1) m={y,0,y*812>=778*65535,false,false};
				m.failed|=!ok;
				if (type==2 && ok) {
					if (m.accepted<255) ++m.accepted;
					if (m.startY>y+8192u) m.rose=true;
				}
				if (type==3 && c->traces<64) {
					hakios_tl("NatHID motion bottom=%u moved=%u rose=%u failed=%u\n",
					    (unsigned)m.bottom,m.accepted,(unsigned)m.rose,(unsigned)m.failed);
				}
			}
		} else if (c->keyDown!=(type==4)) {
			NatKey report={{now,sender,16,0,1},{32,3,16,0},12,64,(unsigned)(type==4),0,0};
			n=sizeof(report);
			ok=c->queue->enqueue(&report,n);
			if (ok) c->keyDown=type==4;
		}
		if (n && (type!=2 || !ok) && c->traces<64) {
			c->traces++;
			hakios_tl("NatHID phase=%u queued=%u\n",type,(unsigned)ok);
		}
	}
	IOLockUnlock(d->guard);
}
