#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "provision_button.h"

static void sample(provision_button_fsm_t *f, bool down, uint64_t t, bool fire)
{
    assert(provision_button_fsm_sample(f, down, t) == fire);
}

static void arm(provision_button_fsm_t *f, uint64_t t)
{
    provision_button_fsm_init(f);
    sample(f, false, t, false);
    sample(f, false, t + 99, false);
    assert(!f->armed);
    sample(f, false, t + 100, false);
    assert(f->armed);
}

int main(void)
{
    provision_button_fsm_t f;
    assert(!provision_button_fsm_sample(NULL, true, 123));
    provision_button_fsm_init(NULL);
    arm(&f, 0);
    sample(&f, true, 101, false);
    sample(&f, true, 130, false);
    assert(!f.stable_pressed);
    sample(&f, true, 131, false);
    assert(f.stable_pressed);
    sample(&f, true, 5130, false);
    sample(&f, true, 5131, true); /* 5000 from accepted, debounced press */
    sample(&f, true, 5131, false); /* repeated timestamp */
    sample(&f, true, 999999, false); /* held forever: exactly once */
    sample(&f, false, 1000000, false);
    sample(&f, false, 1000029, false);
    sample(&f, false, 1000030, false);
    assert(!f.armed);
    sample(&f, false, 1000100, false);
    assert(f.armed);
    sample(&f, true, 1000101, false);
    sample(&f, true, 1000131, false);
    sample(&f, true, 1005131, true);

    /* Boot-held/stuck-low, even much longer than hold, cannot fire. */
    provision_button_fsm_init(&f);
    sample(&f, true, 0, false);
    sample(&f, true, 30, false);
    sample(&f, true, 5000, false);
    sample(&f, true, 999999, false);
    sample(&f, false, 1000000, false);
    sample(&f, false, 1000099, false);
    assert(!f.armed);
    sample(&f, true, 1000100, false); /* no stable release */
    sample(&f, true, 1000130, false);
    sample(&f, true, 2000000, false);
    sample(&f, false, 2000001, false);
    sample(&f, false, 2000101, false);
    sample(&f, true, 2000102, false);
    sample(&f, true, 2000132, false);
    sample(&f, true, 2005132, true);

    /* Startup release bounce restarts the 100 ms interval. */
    provision_button_fsm_init(&f);
    sample(&f, false, 0, false);
    sample(&f, true, 99, false);
    sample(&f, false, 100, false);
    sample(&f, false, 199, false);
    assert(!f.armed);
    sample(&f, false, 200, false);
    assert(f.armed);

    /* Press chatter cannot start the hold clock until debounced. */
    sample(&f, true, 201, false);
    sample(&f, false, 230, false);
    sample(&f, true, 231, false);
    sample(&f, false, 260, false);
    sample(&f, true, 261, false);
    sample(&f, true, 291, false);
    sample(&f, true, 5290, false);
    sample(&f, true, 5291, true);
    /* A bouncing release cannot authorize a second event. */
    sample(&f, false, 5292, false);
    sample(&f, true, 5321, false);
    sample(&f, true, 20000, false);

    /* Debounced release before threshold cancels the old hold. */
    arm(&f, 0);
    sample(&f, true, 101, false);
    sample(&f, true, 131, false);
    sample(&f, false, 5000, false);
    sample(&f, false, 5030, false);
    sample(&f, false, 5100, false);
    sample(&f, true, 5101, false);
    sample(&f, true, 5131, false);
    sample(&f, true, 10130, false);
    sample(&f, true, 10131, true);

    /* A raw release exactly at threshold must not fire on that edge. */
    arm(&f, 0);
    sample(&f, true, 101, false);
    sample(&f, true, 131, false);
    sample(&f, false, 5131, false);
    sample(&f, false, 5161, false);
    assert(!f.armed);

    /* A debounced but only 99 ms release after firing must not rearm.
     * Use a nonzero uptime and delayed sampling, as in the timer adapter. */
    arm(&f, 123456000);
    sample(&f, true, 123456101, false);
    sample(&f, true, 123456141, false); /* sampler delayed beyond 30 ms */
    sample(&f, true, 123461140, false);
    sample(&f, true, 123461141, true);
    sample(&f, false, 123461142, false);
    sample(&f, false, 123461172, false);
    sample(&f, false, 123461241, false);
    assert(!f.armed);
    sample(&f, true, 123461242, false);
    sample(&f, true, 123461272, false);
    sample(&f, true, 123471272, false);
    /* A subsequent full release rearms; hold still starts at debounce. */
    sample(&f, false, 123471273, false);
    sample(&f, false, 123471372, false);
    assert(!f.armed);
    sample(&f, false, 123471373, false);
    assert(f.armed);
    sample(&f, false, 123471373, false); /* equal timestamps are allowed */
    sample(&f, true, 123471374, false);
    sample(&f, true, 123471403, false);
    assert(!f.stable_pressed);
    sample(&f, true, 123471404, false);
    sample(&f, true, 123476403, false);
    sample(&f, true, 123476404, true);

    /* Existing non-wrapping monotonic boundary remains supported. */
    arm(&f, UINT64_MAX - 6000);
    sample(&f, true, UINT64_MAX - 5899, false);
    sample(&f, true, UINT64_MAX - 5869, false);
    sample(&f, true, UINT64_MAX - 869, true);
    puts("provision button real-C FSM: PASS");
    return 0;
}
