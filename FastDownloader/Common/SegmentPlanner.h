#ifndef _FD_SEGMENT_PLANNER_H_
#define _FD_SEGMENT_PLANNER_H_

#include "../kernel/kernelTypes.h"

// One contiguous byte range of the file, downloaded by a single worker
struct Segment {
	uint32 offset;
	uint32 length;
};

// Divides a file into segments for parallel downloading
class SegmentPlanner {
public:
	// Splits 'size' bytes into at most 'n' segments and writes them into 'out'
	// Returns the number of segments created (0 if 'size' or 'n' is 0)
	static uint32 Split(uint32 size, uint32 n, Segment* out) {
		if (n == 0 || size == 0) return 0;
		// Never create more segments than there are bytes
		if (n > size) n = size;
		uint32 base = size / n;
		uint32 rem = size % n;
		// Starting offset of the next segment
		uint32 off = 0;
		for (uint32 i = 0; i < n; i++) {
			// The first 'rem' segments get one extra byte, so lengths differ by at most 1
			uint32 len = base + (i < rem ? 1 : 0);
			out[i].offset = off;
			out[i].length = len;
			off += len;
		}
		return n;
	}
};

#endif