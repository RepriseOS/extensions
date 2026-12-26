/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "../shared/queue.h"

/* The queue and the place in it, in two files that outlast a restart. The larger
 * one, with the IDs, is written only for another queue. UI task, while the iPod
 * has its disk. */

void state_write(const struct queue *queue);

/* What was written last; rv_free it. NULL for none, and for files that are
 * damaged. */
struct queue *state_read(void);

/* Nothing is to come back. */
void state_forget(void);
int state_is_there(void);
