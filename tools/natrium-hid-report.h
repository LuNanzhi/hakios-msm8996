/* IOHIDFamily 1787.120.4 queue format: 28-byte header, fixed-point contacts. */
#pragma once
#include <stdint.h>
struct NatQueueHeader {
	uint64_t time, sender;
	uint32_t options, attributes, count;
} __attribute__((packed, aligned(4)));
struct NatEventHeader { uint32_t size, type, flags, depth; };
struct NatKey {
	NatQueueHeader q;
	NatEventHeader event;
	uint16_t page, usage;
	uint32_t down, modifiers, presses;
};
struct NatDigit {
	NatEventHeader event;
	uint32_t x, y, z, index, transducer, identity, mask, childMask, buttons;
	uint32_t pressure, aux, twist, orientation, shape[6], generation, willUpdate, didUpdate;
};
struct NatHand { NatQueueHeader q; NatDigit digits[11]; };
static_assert(sizeof(NatQueueHeader)==28 && sizeof(NatKey)==60 && sizeof(NatDigit)==104, "HID ABI");

struct NatContacts {
	struct Point { uint32_t x, y; bool held, edge; } points[10];
	unsigned encode(NatHand &out, uint64_t now, uint64_t sender, unsigned type, unsigned slot,
	    unsigned x, unsigned y) {
		if (slot>=10 || type<1 || type>3 || x>65535 || y>65535) return 0;
		Point &p=points[slot];
		if (p.held == (type==1)) return 0;
		if (type==1) p.edge = x*375<=16*65535 || x*375>=359*65535 ||
		    y*812<=16*65535 || y*812>=778*65535;
		p.held=type!=3;
		p.x=x+(x>=32768);
		p.y=y+(y>=32768);
		unsigned change=type==2 ? 4 : 3;
		out.q={now,sender,0x13,0,1};
		NatDigit &hand=out.digits[0];
		hand.event={sizeof(NatDigit),11,0x80013,0};
		hand.x=p.x; hand.y=p.y; hand.transducer=3;
		hand.mask=change & ~1u; hand.childMask=change;
		for (unsigned i=0;i<10;i++) {
			const Point &f=points[i];
			if (!f.held && i!=slot) continue;
			NatDigit &d=out.digits[out.q.count++];
			d.event={sizeof(NatDigit),11,0x80011u | (f.held ? 0x30000u : 0u),1};
			d.index=i+1; d.identity=i+2; d.transducer=2;
			d.mask=(i==slot ? change : 0u) | (f.edge ? 0x800u : 0u);
			d.x=f.x; d.y=f.y; d.pressure=f.held ? 65536 : 0;
			d.orientation=2; d.shape[3]=d.shape[4]=5u<<16;
			if (f.held) hand.event.flags|=0x30000;
		}
		return (unsigned)(sizeof(out.q)+out.q.count*sizeof(NatDigit));
	}
};
