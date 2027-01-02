#include "openosc/ui/scope/cvbs_flow_trace.hpp"
#if OPENOSC_CVBS_FLOW_TRACE
#include "openosc/platform/board.hpp"
#include "stm32h7xx.h"
namespace openosc::plot::cvbs_flow {
// A dedicated, zeroed diagnostic section in spare AXI memory. DTCM stack,
// acquisition arena and all DMA guard reserves retain their existing sizes.
__attribute__((section(".cvbs_trace"),aligned(32))) Trace trace;
Trace::Stamp now() { return {Board::milliseconds(),DWT->CYCCNT}; }
void event(Event kind,uint32_t sequence,uint32_t a,uint32_t b,uint16_t detail) {
    if(trace.active()) trace.append(kind,now(),sequence,a,b,detail);
}
void block(Reason why,uint32_t sequence,uint32_t a,uint32_t b) {
    if(trace.active()) trace.block(why,now(),sequence,a,b);
}
}
#endif
