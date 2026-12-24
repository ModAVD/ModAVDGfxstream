// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "explicit_render_present_broker.h"

namespace gfxstream::host::present_input {
// Native instance-owner APIs only; none accepts an app registration or a
// guest-asserted authorization value. Install is the final integration step,
// after typed producer registry + actual renderer IPC are genuinely ready.
bool installProductionPresentBroker(std::shared_ptr<PresentBroker>);
std::shared_ptr<PresentBroker> currentProductionPresentBroker();
bool productionPresentReady();
bool productionPresentConfigured();
void setProductionPresentTransportReady(bool ready);
void* openProductionPresentPort(uint32_t role);
void closeProductionPresentPort(void* endpoint);
int requestProductionPresentPort(void* endpoint,const void* bytes,uint32_t len,
                                void* reply,uint32_t capacity);
}
