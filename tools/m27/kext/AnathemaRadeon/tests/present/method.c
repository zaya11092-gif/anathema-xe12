/* SPDX-License-Identifier: MIT */
/* Use just the method tables. No early_init, microcode, ring startup or hardware access. */
#if TEST_SDMA == 52
#include "sdma_v5_2.c"
void use_sdma52(struct amdgpu_device *adev)
{
	sdma_v5_2_set_ring_funcs(adev);
	sdma_v5_2_set_buffer_funcs(adev);
}
#elif TEST_SDMA == 60
#include "sdma_v6_0.c"
void use_sdma60(struct amdgpu_device *adev)
{
	sdma_v6_0_set_ring_funcs(adev);
	sdma_v6_0_set_buffer_funcs(adev);
}
#else
#error "Select SDMA 5.2 or 6.0"
#endif
