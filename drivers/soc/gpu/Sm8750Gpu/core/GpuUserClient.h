/* SPDX-License-Identifier: MIT */
#ifndef GPU_USER_CLIENT_H
#define GPU_USER_CLIENT_H
#include "GpuDevice.h"
class IOService;
class IOUserClient;
class OSDictionary;

/* Starts the device with IOKit's side of the services (surfaces, mappings) and publishes it: programs can open it from here on. */
IOReturn GpuPublish(GpuDevice *,GpuDeviceConfig);
/* The device once it is published. */
GpuDevice *GpuPublished();
/* IOService::newUserClient of a service that stands for the GPU. */
IOReturn GpuNewUserClient(IOService *provider,task_t,void *security,uint32_t type,OSDictionary *properties,IOUserClient **);
#endif
