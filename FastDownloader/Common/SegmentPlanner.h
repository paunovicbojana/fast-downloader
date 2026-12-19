#ifndef _FD_SEGMENT_PLANNER_H_
#define _FD_SEGMENT_PLANNER_H_

#include "../kernel/kernelTypes.h"

struct Segment {
	uint32 offset;
	uint32 length;
};

class SegmentPlanner {
public:
	static uint32 Split(uint32 size, uint32 n, Segment* out) {
		if (n == 0 || size == 0) return 0;
		if (n > size) n = size;
		uint32 base = size / n;
		uint32 rem = size % n;
		uint32 off = 0;
		for (uint32 i = 0; i < n; i++) {
			uint32 len = base + (i < rem ? 1 : 0);
			out[i].offset = off;
			out[i].length = len;
			off += len;
		}
		return n;
	}
};

#endif
