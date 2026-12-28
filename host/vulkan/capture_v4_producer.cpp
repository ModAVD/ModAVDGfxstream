// SPDX-License-Identifier: Apache-2.0
#include "capture_v4_producer.h"

#include <atomic>
#include <cstring>
#include <vector>

#include "gfxstream/common/logging.h"
#include "host-depth-capture.h"
#include "vk_common_operations.h"

#ifdef _WIN32
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>
#endif

namespace gfxstream::host::vk {

#ifdef _WIN32
using Microsoft::WRL::ComPtr;
namespace wire = modavd::capture_v4;

namespace {

constexpr uint32_t kMaxDescriptors = 8;

// Precompiled SPIR-V from capture_v4_normalize.comp
constexpr uint32_t kCaptureV4NormalizeSpv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x000000d5, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00060010, 0x00000004,
    0x00000011, 0x00000008, 0x00000008, 0x00000001, 0x00030003, 0x00000002, 0x000001c2, 0x00040005,
    0x00000004, 0x6e69616d, 0x00000000, 0x00030005, 0x00000009, 0x00000070, 0x00080005, 0x0000000d,
    0x475f6c67, 0x61626f6c, 0x766e496c, 0x7461636f, 0x496e6f69, 0x00000044, 0x00040005, 0x00000018,
    0x61726150, 0x0000736d, 0x00050006, 0x00000018, 0x00000000, 0x57747364, 0x00000000, 0x00050006,
    0x00000018, 0x00000001, 0x48747364, 0x00000000, 0x00060006, 0x00000018, 0x00000002, 0x43637273,
    0x726f6c6f, 0x00000057, 0x00060006, 0x00000018, 0x00000003, 0x43637273, 0x726f6c6f, 0x00000048,
    0x00060006, 0x00000018, 0x00000004, 0x44637273, 0x68747065, 0x00000057, 0x00060006, 0x00000018,
    0x00000005, 0x44637273, 0x68747065, 0x00000048, 0x00050006, 0x00000018, 0x00000006, 0x746f527a,
    0x00676544, 0x00050006, 0x00000018, 0x00000007, 0x67616c66, 0x00000073, 0x00030005, 0x0000001a,
    0x00006370, 0x00030005, 0x00000032, 0x00007675, 0x00030005, 0x00000040, 0x00767572, 0x00030005,
    0x0000006c, 0x00767563, 0x00040005, 0x00000079, 0x6f6f4363, 0x00006472, 0x00040005, 0x00000095,
    0x6f6c6f63, 0x00000072, 0x00050005, 0x00000099, 0x63725375, 0x6f6c6f43, 0x00000072, 0x00050005,
    0x000000a9, 0x74734475, 0x6f6c6f43, 0x00000072, 0x00040005, 0x000000ad, 0x6f6f4364, 0x00006472,
    0x00040005, 0x000000c5, 0x74706564, 0x00000068, 0x00050005, 0x000000c6, 0x63725375, 0x74706544,
    0x00000068, 0x00050005, 0x000000ce, 0x74734475, 0x74706544, 0x00000068, 0x00040047, 0x0000000d,
    0x0000000b, 0x0000001c, 0x00050048, 0x00000018, 0x00000000, 0x00000023, 0x00000000, 0x00050048,
    0x00000018, 0x00000001, 0x00000023, 0x00000004, 0x00050048, 0x00000018, 0x00000002, 0x00000023,
    0x00000008, 0x00050048, 0x00000018, 0x00000003, 0x00000023, 0x0000000c, 0x00050048, 0x00000018,
    0x00000004, 0x00000023, 0x00000010, 0x00050048, 0x00000018, 0x00000005, 0x00000023, 0x00000014,
    0x00050048, 0x00000018, 0x00000006, 0x00000023, 0x00000018, 0x00050048, 0x00000018, 0x00000007,
    0x00000023, 0x0000001c, 0x00030047, 0x00000018, 0x00000002, 0x00040047, 0x00000099, 0x00000022,
    0x00000000, 0x00040047, 0x00000099, 0x00000021, 0x00000000, 0x00040047, 0x000000a9, 0x00000022,
    0x00000000, 0x00040047, 0x000000a9, 0x00000021, 0x00000002, 0x00030047, 0x000000a9, 0x00000019,
    0x00040047, 0x000000c6, 0x00000022, 0x00000000, 0x00040047, 0x000000c6, 0x00000021, 0x00000001,
    0x00040047, 0x000000ce, 0x00000022, 0x00000000, 0x00040047, 0x000000ce, 0x00000021, 0x00000003,
    0x00030047, 0x000000ce, 0x00000019, 0x00040047, 0x000000d4, 0x0000000b, 0x00000019, 0x00020013,
    0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020, 0x00000001,
    0x00040017, 0x00000007, 0x00000006, 0x00000002, 0x00040020, 0x00000008, 0x00000007, 0x00000007,
    0x00040015, 0x0000000a, 0x00000020, 0x00000000, 0x00040017, 0x0000000b, 0x0000000a, 0x00000003,
    0x00040020, 0x0000000c, 0x00000001, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000001,
    0x00040017, 0x0000000e, 0x0000000a, 0x00000002, 0x00020014, 0x00000012, 0x0004002b, 0x0000000a,
    0x00000013, 0x00000000, 0x00040020, 0x00000014, 0x00000007, 0x00000006, 0x000a001e, 0x00000018,
    0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a,
    0x00040020, 0x00000019, 0x00000009, 0x00000018, 0x0004003b, 0x00000019, 0x0000001a, 0x00000009,
    0x0004002b, 0x00000006, 0x0000001b, 0x00000000, 0x00040020, 0x0000001c, 0x00000009, 0x0000000a,
    0x0004002b, 0x0000000a, 0x00000023, 0x00000001, 0x0004002b, 0x00000006, 0x00000027, 0x00000001,
    0x00030016, 0x0000002f, 0x00000020, 0x00040017, 0x00000030, 0x0000002f, 0x00000002, 0x00040020,
    0x00000031, 0x00000007, 0x00000030, 0x0004002b, 0x0000002f, 0x00000035, 0x3f000000, 0x0005002c,
    0x00000030, 0x00000036, 0x00000035, 0x00000035, 0x0004002b, 0x00000006, 0x00000042, 0x00000006,
    0x0004002b, 0x0000000a, 0x00000045, 0x0000005a, 0x0004002b, 0x0000002f, 0x00000049, 0x3f800000,
    0x00040020, 0x0000004a, 0x00000007, 0x0000002f, 0x0004002b, 0x0000000a, 0x00000054, 0x000000b4,
    0x0004002b, 0x0000000a, 0x00000062, 0x0000010e, 0x0004002b, 0x00000006, 0x0000006e, 0x00000007,
    0x0004002b, 0x00000006, 0x0000007b, 0x00000002, 0x0004002b, 0x00000006, 0x0000007f, 0x00000003,
    0x0004002b, 0x0000002f, 0x00000086, 0x00000000, 0x0005002c, 0x00000030, 0x00000087, 0x00000086,
    0x00000086, 0x00040017, 0x00000093, 0x0000002f, 0x00000004, 0x00040020, 0x00000094, 0x00000007,
    0x00000093, 0x00090019, 0x00000096, 0x0000002f, 0x00000001, 0x00000000, 0x00000000, 0x00000000,
    0x00000001, 0x00000000, 0x0003001b, 0x00000097, 0x00000096, 0x00040020, 0x00000098, 0x00000000,
    0x00000097, 0x0004003b, 0x00000098, 0x00000099, 0x00000000, 0x0004002b, 0x0000000a, 0x000000a0,
    0x00000002, 0x00090019, 0x000000a7, 0x0000002f, 0x00000001, 0x00000000, 0x00000000, 0x00000000,
    0x00000002, 0x00000004, 0x00040020, 0x000000a8, 0x00000000, 0x000000a7, 0x0004003b, 0x000000a8,
    0x000000a9, 0x00000000, 0x0004002b, 0x00000006, 0x000000af, 0x00000004, 0x0004002b, 0x00000006,
    0x000000b3, 0x00000005, 0x0004003b, 0x00000098, 0x000000c6, 0x00000000, 0x00090019, 0x000000cc,
    0x0000002f, 0x00000001, 0x00000000, 0x00000000, 0x00000000, 0x00000002, 0x00000003, 0x00040020,
    0x000000cd, 0x00000000, 0x000000cc, 0x0004003b, 0x000000cd, 0x000000ce, 0x00000000, 0x0004002b,
    0x0000000a, 0x000000d3, 0x00000008, 0x0006002c, 0x0000000b, 0x000000d4, 0x000000d3, 0x000000d3,
    0x00000023, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x0004003b, 0x00000008, 0x00000009, 0x00000007, 0x0004003b, 0x00000031, 0x00000032, 0x00000007,
    0x0004003b, 0x00000031, 0x00000040, 0x00000007, 0x0004003b, 0x00000031, 0x0000006c, 0x00000007,
    0x0004003b, 0x00000008, 0x00000079, 0x00000007, 0x0004003b, 0x00000094, 0x00000095, 0x00000007,
    0x0004003b, 0x00000008, 0x000000ad, 0x00000007, 0x0004003b, 0x0000004a, 0x000000c5, 0x00000007,
    0x0004003d, 0x0000000b, 0x0000000f, 0x0000000d, 0x0007004f, 0x0000000e, 0x00000010, 0x0000000f,
    0x0000000f, 0x00000000, 0x00000001, 0x0004007c, 0x00000007, 0x00000011, 0x00000010, 0x0003003e,
    0x00000009, 0x00000011, 0x00050041, 0x00000014, 0x00000015, 0x00000009, 0x00000013, 0x0004003d,
    0x00000006, 0x00000016, 0x00000015, 0x0004007c, 0x0000000a, 0x00000017, 0x00000016, 0x00050041,
    0x0000001c, 0x0000001d, 0x0000001a, 0x0000001b, 0x0004003d, 0x0000000a, 0x0000001e, 0x0000001d,
    0x000500ae, 0x00000012, 0x0000001f, 0x00000017, 0x0000001e, 0x000400a8, 0x00000012, 0x00000020,
    0x0000001f, 0x000300f7, 0x00000022, 0x00000000, 0x000400fa, 0x00000020, 0x00000021, 0x00000022,
    0x000200f8, 0x00000021, 0x00050041, 0x00000014, 0x00000024, 0x00000009, 0x00000023, 0x0004003d,
    0x00000006, 0x00000025, 0x00000024, 0x0004007c, 0x0000000a, 0x00000026, 0x00000025, 0x00050041,
    0x0000001c, 0x00000028, 0x0000001a, 0x00000027, 0x0004003d, 0x0000000a, 0x00000029, 0x00000028,
    0x000500ae, 0x00000012, 0x0000002a, 0x00000026, 0x00000029, 0x000200f9, 0x00000022, 0x000200f8,
    0x00000022, 0x000700f5, 0x00000012, 0x0000002b, 0x0000001f, 0x00000005, 0x0000002a, 0x00000021,
    0x000300f7, 0x0000002d, 0x00000000, 0x000400fa, 0x0000002b, 0x0000002c, 0x0000002d, 0x000200f8,
    0x0000002c, 0x000100fd, 0x000200f8, 0x0000002d, 0x0004003d, 0x00000007, 0x00000033, 0x00000009,
    0x0004006f, 0x00000030, 0x00000034, 0x00000033, 0x00050081, 0x00000030, 0x00000037, 0x00000034,
    0x00000036, 0x00050041, 0x0000001c, 0x00000038, 0x0000001a, 0x0000001b, 0x0004003d, 0x0000000a,
    0x00000039, 0x00000038, 0x00040070, 0x0000002f, 0x0000003a, 0x00000039, 0x00050041, 0x0000001c,
    0x0000003b, 0x0000001a, 0x00000027, 0x0004003d, 0x0000000a, 0x0000003c, 0x0000003b, 0x00040070,
    0x0000002f, 0x0000003d, 0x0000003c, 0x00050050, 0x00000030, 0x0000003e, 0x0000003a, 0x0000003d,
    0x00050088, 0x00000030, 0x0000003f, 0x00000037, 0x0000003e, 0x0003003e, 0x00000032, 0x0000003f,
    0x0004003d, 0x00000030, 0x00000041, 0x00000032, 0x0003003e, 0x00000040, 0x00000041, 0x00050041,
    0x0000001c, 0x00000043, 0x0000001a, 0x00000042, 0x0004003d, 0x0000000a, 0x00000044, 0x00000043,
    0x000500aa, 0x00000012, 0x00000046, 0x00000044, 0x00000045, 0x000300f7, 0x00000048, 0x00000000,
    0x000400fa, 0x00000046, 0x00000047, 0x00000051, 0x000200f8, 0x00000047, 0x00050041, 0x0000004a,
    0x0000004b, 0x00000032, 0x00000023, 0x0004003d, 0x0000002f, 0x0000004c, 0x0000004b, 0x00050083,
    0x0000002f, 0x0000004d, 0x00000049, 0x0000004c, 0x00050041, 0x0000004a, 0x0000004e, 0x00000032,
    0x00000013, 0x0004003d, 0x0000002f, 0x0000004f, 0x0000004e, 0x00050050, 0x00000030, 0x00000050,
    0x0000004d, 0x0000004f, 0x0003003e, 0x00000040, 0x00000050, 0x000200f9, 0x00000048, 0x000200f8,
    0x00000051, 0x00050041, 0x0000001c, 0x00000052, 0x0000001a, 0x00000042, 0x0004003d, 0x0000000a,
    0x00000053, 0x00000052, 0x000500aa, 0x00000012, 0x00000055, 0x00000053, 0x00000054, 0x000300f7,
    0x00000057, 0x00000000, 0x000400fa, 0x00000055, 0x00000056, 0x0000005f, 0x000200f8, 0x00000056,
    0x00050041, 0x0000004a, 0x00000058, 0x00000032, 0x00000013, 0x0004003d, 0x0000002f, 0x00000059,
    0x00000058, 0x00050083, 0x0000002f, 0x0000005a, 0x00000049, 0x00000059, 0x00050041, 0x0000004a,
    0x0000005b, 0x00000032, 0x00000023, 0x0004003d, 0x0000002f, 0x0000005c, 0x0000005b, 0x00050083,
    0x0000002f, 0x0000005d, 0x00000049, 0x0000005c, 0x00050050, 0x00000030, 0x0000005e, 0x0000005a,
    0x0000005d, 0x0003003e, 0x00000040, 0x0000005e, 0x000200f9, 0x00000057, 0x000200f8, 0x0000005f,
    0x00050041, 0x0000001c, 0x00000060, 0x0000001a, 0x00000042, 0x0004003d, 0x0000000a, 0x00000061,
    0x00000060, 0x000500aa, 0x00000012, 0x00000063, 0x00000061, 0x00000062, 0x000300f7, 0x00000065,
    0x00000000, 0x000400fa, 0x00000063, 0x00000064, 0x00000065, 0x000200f8, 0x00000064, 0x00050041,
    0x0000004a, 0x00000066, 0x00000032, 0x00000023, 0x0004003d, 0x0000002f, 0x00000067, 0x00000066,
    0x00050041, 0x0000004a, 0x00000068, 0x00000032, 0x00000013, 0x0004003d, 0x0000002f, 0x00000069,
    0x00000068, 0x00050083, 0x0000002f, 0x0000006a, 0x00000049, 0x00000069, 0x00050050, 0x00000030,
    0x0000006b, 0x00000067, 0x0000006a, 0x0003003e, 0x00000040, 0x0000006b, 0x000200f9, 0x00000065,
    0x000200f8, 0x00000065, 0x000200f9, 0x00000057, 0x000200f8, 0x00000057, 0x000200f9, 0x00000048,
    0x000200f8, 0x00000048, 0x0004003d, 0x00000030, 0x0000006d, 0x00000040, 0x0003003e, 0x0000006c,
    0x0000006d, 0x00050041, 0x0000001c, 0x0000006f, 0x0000001a, 0x0000006e, 0x0004003d, 0x0000000a,
    0x00000070, 0x0000006f, 0x000500c7, 0x0000000a, 0x00000071, 0x00000070, 0x00000023, 0x000500ab,
    0x00000012, 0x00000072, 0x00000071, 0x00000013, 0x000300f7, 0x00000074, 0x00000000, 0x000400fa,
    0x00000072, 0x00000073, 0x00000074, 0x000200f8, 0x00000073, 0x00050041, 0x0000004a, 0x00000075,
    0x0000006c, 0x00000023, 0x0004003d, 0x0000002f, 0x00000076, 0x00000075, 0x00050083, 0x0000002f,
    0x00000077, 0x00000049, 0x00000076, 0x00050041, 0x0000004a, 0x00000078, 0x0000006c, 0x00000023,
    0x0003003e, 0x00000078, 0x00000077, 0x000200f9, 0x00000074, 0x000200f8, 0x00000074, 0x0004003d,
    0x00000030, 0x0000007a, 0x0000006c, 0x00050041, 0x0000001c, 0x0000007c, 0x0000001a, 0x0000007b,
    0x0004003d, 0x0000000a, 0x0000007d, 0x0000007c, 0x00040070, 0x0000002f, 0x0000007e, 0x0000007d,
    0x00050041, 0x0000001c, 0x00000080, 0x0000001a, 0x0000007f, 0x0004003d, 0x0000000a, 0x00000081,
    0x00000080, 0x00040070, 0x0000002f, 0x00000082, 0x00000081, 0x00050050, 0x00000030, 0x00000083,
    0x0000007e, 0x00000082, 0x00050085, 0x00000030, 0x00000084, 0x0000007a, 0x00000083, 0x0006000c,
    0x00000030, 0x00000085, 0x00000001, 0x00000008, 0x00000084, 0x00050041, 0x0000001c, 0x00000088,
    0x0000001a, 0x0000007b, 0x0004003d, 0x0000000a, 0x00000089, 0x00000088, 0x00050082, 0x0000000a,
    0x0000008a, 0x00000089, 0x00000023, 0x00040070, 0x0000002f, 0x0000008b, 0x0000008a, 0x00050041,
    0x0000001c, 0x0000008c, 0x0000001a, 0x0000007f, 0x0004003d, 0x0000000a, 0x0000008d, 0x0000008c,
    0x00050082, 0x0000000a, 0x0000008e, 0x0000008d, 0x00000023, 0x00040070, 0x0000002f, 0x0000008f,
    0x0000008e, 0x00050050, 0x00000030, 0x00000090, 0x0000008b, 0x0000008f, 0x0008000c, 0x00000030,
    0x00000091, 0x00000001, 0x0000002b, 0x00000085, 0x00000087, 0x00000090, 0x0004006e, 0x00000007,
    0x00000092, 0x00000091, 0x0003003e, 0x00000079, 0x00000092, 0x0004003d, 0x00000097, 0x0000009a,
    0x00000099, 0x0004003d, 0x00000007, 0x0000009b, 0x00000079, 0x00040064, 0x00000096, 0x0000009c,
    0x0000009a, 0x0007005f, 0x00000093, 0x0000009d, 0x0000009c, 0x0000009b, 0x00000002, 0x0000001b,
    0x0003003e, 0x00000095, 0x0000009d, 0x00050041, 0x0000001c, 0x0000009e, 0x0000001a, 0x0000006e,
    0x0004003d, 0x0000000a, 0x0000009f, 0x0000009e, 0x000500c7, 0x0000000a, 0x000000a1, 0x0000009f,
    0x000000a0, 0x000500ab, 0x00000012, 0x000000a2, 0x000000a1, 0x00000013, 0x000300f7, 0x000000a4,
    0x00000000, 0x000400fa, 0x000000a2, 0x000000a3, 0x000000a4, 0x000200f8, 0x000000a3, 0x0004003d,
    0x00000093, 0x000000a5, 0x00000095, 0x0009004f, 0x00000093, 0x000000a6, 0x000000a5, 0x000000a5,
    0x00000002, 0x00000001, 0x00000000, 0x00000003, 0x0003003e, 0x00000095, 0x000000a6, 0x000200f9,
    0x000000a4, 0x000200f8, 0x000000a4, 0x0004003d, 0x000000a7, 0x000000aa, 0x000000a9, 0x0004003d,
    0x00000007, 0x000000ab, 0x00000009, 0x0004003d, 0x00000093, 0x000000ac, 0x00000095, 0x00040063,
    0x000000aa, 0x000000ab, 0x000000ac, 0x0004003d, 0x00000030, 0x000000ae, 0x00000040, 0x00050041,
    0x0000001c, 0x000000b0, 0x0000001a, 0x000000af, 0x0004003d, 0x0000000a, 0x000000b1, 0x000000b0,
    0x00040070, 0x0000002f, 0x000000b2, 0x000000b1, 0x00050041, 0x0000001c, 0x000000b4, 0x0000001a,
    0x000000b3, 0x0004003d, 0x0000000a, 0x000000b5, 0x000000b4, 0x00040070, 0x0000002f, 0x000000b6,
    0x000000b5, 0x00050050, 0x00000030, 0x000000b7, 0x000000b2, 0x000000b6, 0x00050085, 0x00000030,
    0x000000b8, 0x000000ae, 0x000000b7, 0x0006000c, 0x00000030, 0x000000b9, 0x00000001, 0x00000008,
    0x000000b8, 0x00050041, 0x0000001c, 0x000000ba, 0x0000001a, 0x000000af, 0x0004003d, 0x0000000a,
    0x000000bb, 0x000000ba, 0x00050082, 0x0000000a, 0x000000bc, 0x000000bb, 0x00000023, 0x00040070,
    0x0000002f, 0x000000bd, 0x000000bc, 0x00050041, 0x0000001c, 0x000000be, 0x0000001a, 0x000000b3,
    0x0004003d, 0x0000000a, 0x000000bf, 0x000000be, 0x00050082, 0x0000000a, 0x000000c0, 0x000000bf,
    0x00000023, 0x00040070, 0x0000002f, 0x000000c1, 0x000000c0, 0x00050050, 0x00000030, 0x000000c2,
    0x000000bd, 0x000000c1, 0x0008000c, 0x00000030, 0x000000c3, 0x00000001, 0x0000002b, 0x000000b9,
    0x00000087, 0x000000c2, 0x0004006e, 0x00000007, 0x000000c4, 0x000000c3, 0x0003003e, 0x000000ad,
    0x000000c4, 0x0004003d, 0x00000097, 0x000000c7, 0x000000c6, 0x0004003d, 0x00000007, 0x000000c8,
    0x000000ad, 0x00040064, 0x00000096, 0x000000c9, 0x000000c7, 0x0007005f, 0x00000093, 0x000000ca,
    0x000000c9, 0x000000c8, 0x00000002, 0x0000001b, 0x00050051, 0x0000002f, 0x000000cb, 0x000000ca,
    0x00000000, 0x0003003e, 0x000000c5, 0x000000cb, 0x0004003d, 0x000000cc, 0x000000cf, 0x000000ce,
    0x0004003d, 0x00000007, 0x000000d0, 0x00000009, 0x0004003d, 0x0000002f, 0x000000d1, 0x000000c5,
    0x00070050, 0x00000093, 0x000000d2, 0x000000d1, 0x00000086, 0x00000086, 0x00000049, 0x00040063,
    0x000000cf, 0x000000d0, 0x000000d2, 0x000100fd, 0x00010038,
};

struct NormalizePushConstants {
    uint32_t dstW = 0;
    uint32_t dstH = 0;
    uint32_t srcColorW = 0;
    uint32_t srcColorH = 0;
    uint32_t srcDepthW = 0;
    uint32_t srcDepthH = 0;
    uint32_t zRotDeg = 0;
    uint32_t flags = 0;
};

struct LocalHandle {
    HANDLE h = nullptr;
    ~LocalHandle() noexcept { reset(); }
    void reset(HANDLE nh = nullptr) noexcept {
        if (h) CloseHandle(h);
        h = nh;
    }
    LocalHandle() noexcept = default;
    LocalHandle(const LocalHandle&) = delete;
    LocalHandle& operator=(const LocalHandle&) = delete;
};

uint64_t allocObjectId() noexcept {
    static std::atomic<uint64_t> sNext{1000};
    return sNext.fetch_add(1, std::memory_order_relaxed);
}

bool luidMatches(LUID a, LUID b) noexcept {
    return a.HighPart == b.HighPart && a.LowPart == b.LowPart;
}

}  // namespace

struct CaptureV4Producer::Impl {
    struct SharedTex {
        ComPtr<ID3D12Resource> d3dRes;
        LocalHandle handle;
        uint64_t objectId = 0;
        uint64_t allocId = 0;
        uint64_t allocBytes = 0;
        VkImage vkImage = VK_NULL_HANDLE;
        VkDeviceMemory vkMem = VK_NULL_HANDLE;
        VkImageView vkView = VK_NULL_HANDLE;
    };

    struct Slot {
        SharedTex color;
        SharedTex depth;
        ComPtr<ID3D12Fence> readyFence;
        ComPtr<ID3D12Fence> retiredFence;
        LocalHandle readyHandle;
        LocalHandle retiredHandle;
        uint64_t readyObjId = 0;
        uint64_t retiredObjId = 0;
        VkSemaphore readySem = VK_NULL_HANDLE;
        VkFence submitFence = VK_NULL_HANDLE;
        VkCommandPool cmdPool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        uint64_t generation = 0;
        uint64_t nextValue = 1;
        uint64_t pendingRetiredValue = 0;
        bool hasSubmitFencePending = false;
        bool publishedPending = false;
    };

    struct ImportedDepth {
        uint32_t epoch = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        VkSemaphore semaphore = VK_NULL_HANDLE;
        VkImage images[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkDeviceMemory mems[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkImageView views[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    };

    struct GlUploadStaging {
        uint32_t width = 0;
        uint32_t height = 0;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory bufferMem = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize mappedSize = 0;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory imageMem = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    VkEmulation& emu;
    VulkanDispatch* ivk = nullptr;
    VulkanDispatch* dvk = nullptr;
    VkPhysicalDevice physdev = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::shared_ptr<gfxstream::base::Lock> queueLock;
    uint32_t queueFamily = 0;
    VkPhysicalDeviceMemoryProperties memProps{};
    uint64_t adapterLuidU64 = 0;
    LUID adapterLuid{};

    PFN_vkGetPhysicalDeviceProperties2 fnGetProps2 = nullptr;
    PFN_vkGetPhysicalDeviceImageFormatProperties2 fnGetImgFmt2 = nullptr;
    PFN_vkGetPhysicalDeviceExternalSemaphoreProperties fnGetExtSem = nullptr;
    PFN_vkGetMemoryWin32HandlePropertiesKHR fnGetMemProps = nullptr;
    PFN_vkImportSemaphoreWin32HandleKHR fnImportSem = nullptr;

    ComPtr<ID3D12Device> d3dDevice;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool dsPool = VK_NULL_HANDLE;

    uint32_t ringWidth = 0;
    uint32_t ringHeight = 0;
    std::array<Slot, wire::kMaxPendingBundles> slots{};
    ImportedDepth importedDepth{};
    GlUploadStaging glStaging{};

    explicit Impl(VkEmulation& e) noexcept : emu(e) {}
    ~Impl() noexcept { destroy(); }

    bool init() noexcept {
        ivk = emu.getInstanceDispatch();
        dvk = emu.getDeviceDispatch();
        physdev = emu.getPhysicalDevice();
        device = emu.getDevice();
        queue = emu.getQueue();
        queueLock = emu.getQueueLock();
        queueFamily = emu.getQueueFamilyIndex();
        if (!ivk || !dvk || !physdev || !device || !queue || !queueLock) {
            return false;
        }
        const VkInstance instance = emu.getInstance();
        fnGetProps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            ivk->vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2"));
        fnGetImgFmt2 = reinterpret_cast<PFN_vkGetPhysicalDeviceImageFormatProperties2>(
            ivk->vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceImageFormatProperties2"));
        fnGetExtSem = reinterpret_cast<PFN_vkGetPhysicalDeviceExternalSemaphoreProperties>(
            ivk->vkGetInstanceProcAddr(instance,
                                       "vkGetPhysicalDeviceExternalSemaphoreProperties"));
        fnGetMemProps = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            dvk->vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandlePropertiesKHR"));
        fnImportSem = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(
            dvk->vkGetDeviceProcAddr(device, "vkImportSemaphoreWin32HandleKHR"));

        if (!fnGetProps2 || !fnGetImgFmt2 || !fnGetExtSem || !fnGetMemProps || !fnImportSem ||
            !dvk->vkCreateComputePipelines || !dvk->vkCmdDispatch) {
            GFXSTREAM_WARNING("CaptureV4Producer: missing required Vulkan Win32/compute procs");
            return false;
        }

        VkPhysicalDeviceIDProperties idProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props2.pNext = &idProps;
        fnGetProps2(physdev, &props2);
        if (!idProps.deviceLUIDValid) {
            GFXSTREAM_WARNING("CaptureV4Producer: physical device has no valid Win32 LUID");
            return false;
        }
        std::memcpy(&adapterLuid, idProps.deviceLUID, VK_LUID_SIZE);
        std::memcpy(&adapterLuidU64, idProps.deviceLUID, sizeof(adapterLuidU64));
        ivk->vkGetPhysicalDeviceMemoryProperties(physdev, &memProps);

        // Verify D3D12 shared texture + storage import capability
        const VkFormat fmts[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_SFLOAT};
        for (VkFormat fmt : fmts) {
            VkPhysicalDeviceExternalImageFormatInfo ext{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
            ext.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
            VkPhysicalDeviceImageFormatInfo2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
            q.pNext = &ext;
            q.format = fmt;
            q.type = VK_IMAGE_TYPE_2D;
            q.tiling = VK_IMAGE_TILING_OPTIMAL;
            q.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VkExternalImageFormatProperties efp{
                VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
            VkImageFormatProperties2 out{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
            out.pNext = &efp;
            if (fnGetImgFmt2(physdev, &q, &out) != VK_SUCCESS ||
                !(efp.externalMemoryProperties.externalMemoryFeatures &
                  VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) {
                GFXSTREAM_WARNING("CaptureV4Producer: D3D12 external image import unsupported");
                return false;
            }
        }

        if (!openD3d12()) return false;
        if (!createComputePipeline()) return false;
        return true;
    }

    bool openD3d12() noexcept {
        static HMODULE dxgiMod =
            LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        static HMODULE d3d12Mod =
            LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dxgiMod || !d3d12Mod) return false;
        auto createFactory =
            reinterpret_cast<decltype(&CreateDXGIFactory2)>(GetProcAddress(dxgiMod, "CreateDXGIFactory2"));
        auto createDev =
            reinterpret_cast<decltype(&D3D12CreateDevice)>(GetProcAddress(d3d12Mod, "D3D12CreateDevice"));
        if (!createFactory || !createDev) return false;

        ComPtr<IDXGIFactory6> factory;
        if (FAILED(createFactory(0, IID_PPV_ARGS(&factory)))) return false;

        ComPtr<IDXGIAdapter1> matched;
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> cand;
            if (factory->EnumAdapters1(i, &cand) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(cand->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                luidMatches(desc.AdapterLuid, adapterLuid)) {
                matched = cand;
                break;
            }
        }
        if (!matched) return false;
        if (FAILED(createDev(matched.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&d3dDevice)))) {
            return false;
        }
        return true;
    }

    bool createComputePipeline() noexcept {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = VK_FILTER_NEAREST;
        sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (dvk->vkCreateSampler(device, &sci, nullptr, &sampler) != VK_SUCCESS) return false;

        const VkDescriptorSetLayoutBinding bindings[4] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dlci.bindingCount = 4;
        dlci.pBindings = bindings;
        if (dvk->vkCreateDescriptorSetLayout(device, &dlci, nullptr, &dsLayout) != VK_SUCCESS) {
            return false;
        }

        VkPushConstantRange pcRange{};
        pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pcRange.offset = 0;
        pcRange.size = sizeof(NormalizePushConstants);

        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsLayout;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcRange;
        if (dvk->vkCreatePipelineLayout(device, &plci, nullptr, &pipeLayout) != VK_SUCCESS) {
            return false;
        }

        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = sizeof(kCaptureV4NormalizeSpv);
        smci.pCode = kCaptureV4NormalizeSpv;
        VkShaderModule sm = VK_NULL_HANDLE;
        if (dvk->vkCreateShaderModule(device, &smci, nullptr, &sm) != VK_SUCCESS) return false;

        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = sm;
        cpci.stage.pName = "main";
        cpci.layout = pipeLayout;
        cpci.basePipelineIndex = -1;
        const VkResult r =
            dvk->vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline);
        dvk->vkDestroyShaderModule(device, sm, nullptr);
        if (r != VK_SUCCESS) return false;

        const VkDescriptorPoolSize sizes[2] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxDescriptors * 2},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxDescriptors * 2},
        };
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = kMaxDescriptors;
        dpci.poolSizeCount = 2;
        dpci.pPoolSizes = sizes;
        if (dvk->vkCreateDescriptorPool(device, &dpci, nullptr, &dsPool) != VK_SUCCESS) {
            return false;
        }

        for (size_t i = 0; i < wire::kMaxPendingBundles; ++i) {
            VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = dsPool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &dsLayout;
            if (dvk->vkAllocateDescriptorSets(device, &dsai, &slots[i].ds) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }

    uint32_t findMemType(uint32_t bits, VkMemoryPropertyFlags required,
                         VkMemoryPropertyFlags forbidden = 0) const noexcept {
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
            const auto f = memProps.memoryTypes[i].propertyFlags;
            if ((bits & (1u << i)) && ((f & required) == required) && ((f & forbidden) == 0)) {
                return i;
            }
        }
        return UINT32_MAX;
    }

    bool createSharedSlotTex(SharedTex& out, uint32_t width, uint32_t height, DXGI_FORMAT dxFmt,
                             VkFormat vkFmt) noexcept {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = dxFmt;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask = 1;
        hp.VisibleNodeMask = 1;

        if (FAILED(d3dDevice->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &desc,
                                                      D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      IID_PPV_ARGS(&out.d3dRes)))) {
            return false;
        }
        HANDLE h = nullptr;
        if (FAILED(d3dDevice->CreateSharedHandle(out.d3dRes.Get(), nullptr, GENERIC_ALL, nullptr,
                                                 &h)) ||
            !h) {
            return false;
        }
        out.handle.reset(h);
        const auto allocInfo = d3dDevice->GetResourceAllocationInfo(1, 1, &desc);
        if (allocInfo.SizeInBytes == 0 || allocInfo.SizeInBytes == UINT64_MAX) return false;
        out.allocBytes = allocInfo.SizeInBytes;
        out.objectId = allocObjectId();
        out.allocId = allocObjectId();

        VkExternalMemoryImageCreateInfo extImg{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        extImg.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.pNext = &extImg;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = vkFmt;
        ici.extent = {width, height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (dvk->vkCreateImage(device, &ici, nullptr, &out.vkImage) != VK_SUCCESS) return false;

        VkMemoryRequirements req{};
        dvk->vkGetImageMemoryRequirements(device, out.vkImage, &req);

        VkMemoryWin32HandlePropertiesKHR whp{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        if (fnGetMemProps(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT, h, &whp) !=
            VK_SUCCESS) {
            return false;
        }
        const uint32_t mt = findMemType(req.memoryTypeBits & whp.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mt == UINT32_MAX) return false;

        VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        ded.image = out.vkImage;
        VkImportMemoryWin32HandleInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        imp.pNext = &ded;
        imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        imp.handle = h;
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.pNext = &imp;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = mt;
        if (dvk->vkAllocateMemory(device, &mai, nullptr, &out.vkMem) != VK_SUCCESS ||
            dvk->vkBindImageMemory(device, out.vkImage, out.vkMem, 0) != VK_SUCCESS) {
            return false;
        }

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = out.vkImage;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = vkFmt;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (dvk->vkCreateImageView(device, &ivci, nullptr, &out.vkView) != VK_SUCCESS) return false;
        return true;
    }

    void destroySharedSlotTex(SharedTex& t) noexcept {
        if (t.vkView) dvk->vkDestroyImageView(device, t.vkView, nullptr);
        if (t.vkImage) dvk->vkDestroyImage(device, t.vkImage, nullptr);
        if (t.vkMem) dvk->vkFreeMemory(device, t.vkMem, nullptr);
        t.vkView = VK_NULL_HANDLE;
        t.vkImage = VK_NULL_HANDLE;
        t.vkMem = VK_NULL_HANDLE;
        t.handle.reset();
        t.d3dRes.Reset();
        t.objectId = 0;
        t.allocId = 0;
        t.allocBytes = 0;
    }

    void destroySlots() noexcept {
        for (auto& s : slots) {
            if (s.hasSubmitFencePending && s.submitFence) {
                dvk->vkWaitForFences(device, 1, &s.submitFence, VK_TRUE, 2000000000ULL);
                s.hasSubmitFencePending = false;
            }
            if (s.cmdPool) dvk->vkDestroyCommandPool(device, s.cmdPool, nullptr);
            if (s.submitFence) dvk->vkDestroyFence(device, s.submitFence, nullptr);
            if (s.readySem) dvk->vkDestroySemaphore(device, s.readySem, nullptr);
            destroySharedSlotTex(s.color);
            destroySharedSlotTex(s.depth);
            s.readyHandle.reset();
            s.retiredHandle.reset();
            s.readyFence.Reset();
            s.retiredFence.Reset();
            s.cmdPool = VK_NULL_HANDLE;
            s.cmd = VK_NULL_HANDLE;
            s.submitFence = VK_NULL_HANDLE;
            s.readySem = VK_NULL_HANDLE;
            s.publishedPending = false;
            s.pendingRetiredValue = 0;
        }
        ringWidth = 0;
        ringHeight = 0;
    }

    bool ensureRing(uint32_t width, uint32_t height) noexcept {
        if (ringWidth == width && ringHeight == height && slots[0].color.vkView != VK_NULL_HANDLE) {
            return true;
        }
        // Only resize when all pending submits on device finished.
        for (size_t i = 0; i < wire::kMaxPendingBundles; ++i) {
            if (capture_v4_bridge::isSlotOccupied(static_cast<uint32_t>(i))) {
                return false;
            }
        }
        destroySlots();

        for (size_t i = 0; i < wire::kMaxPendingBundles; ++i) {
            Slot& s = slots[i];
            if (!createSharedSlotTex(s.color, width, height, DXGI_FORMAT_R8G8B8A8_UNORM,
                                     VK_FORMAT_R8G8B8A8_UNORM) ||
                !createSharedSlotTex(s.depth, width, height, DXGI_FORMAT_R32_FLOAT,
                                     VK_FORMAT_R32_SFLOAT)) {
                destroySlots();
                return false;
            }

            if (FAILED(d3dDevice->CreateFence(0, D3D12_FENCE_FLAG_SHARED,
                                              IID_PPV_ARGS(&s.readyFence))) ||
                FAILED(d3dDevice->CreateFence(0, D3D12_FENCE_FLAG_SHARED,
                                              IID_PPV_ARGS(&s.retiredFence)))) {
                destroySlots();
                return false;
            }
            HANDLE rdyH = nullptr, retH = nullptr;
            if (FAILED(d3dDevice->CreateSharedHandle(s.readyFence.Get(), nullptr, GENERIC_ALL,
                                                     nullptr, &rdyH)) ||
                FAILED(d3dDevice->CreateSharedHandle(s.retiredFence.Get(), nullptr, GENERIC_ALL,
                                                     nullptr, &retH)) ||
                !rdyH || !retH) {
                if (rdyH) CloseHandle(rdyH);
                if (retH) CloseHandle(retH);
                destroySlots();
                return false;
            }
            s.readyHandle.reset(rdyH);
            s.retiredHandle.reset(retH);
            s.readyObjId = allocObjectId();
            s.retiredObjId = allocObjectId();
            s.generation += 1;
            s.nextValue = 1;

            VkSemaphoreTypeCreateInfo stci{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
            stci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            sci.pNext = &stci;
            if (dvk->vkCreateSemaphore(device, &sci, nullptr, &s.readySem) != VK_SUCCESS) {
                destroySlots();
                return false;
            }
            VkImportSemaphoreWin32HandleInfoKHR iswi{
                VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
            iswi.semaphore = s.readySem;
            iswi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
            iswi.handle = rdyH;
            if (fnImportSem(device, &iswi) != VK_SUCCESS) {
                destroySlots();
                return false;
            }

            VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if (dvk->vkCreateFence(device, &fci, nullptr, &s.submitFence) != VK_SUCCESS) {
                destroySlots();
                return false;
            }

            VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            cpci.queueFamilyIndex = queueFamily;
            if (dvk->vkCreateCommandPool(device, &cpci, nullptr, &s.cmdPool) != VK_SUCCESS) {
                destroySlots();
                return false;
            }
            VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cbai.commandPool = s.cmdPool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1;
            if (dvk->vkAllocateCommandBuffers(device, &cbai, &s.cmd) != VK_SUCCESS) {
                destroySlots();
                return false;
            }
        }
        ringWidth = width;
        ringHeight = height;
        return true;
    }

    void destroyImportedDepth() noexcept {
        for (size_t i = 0; i < 2; ++i) {
            if (importedDepth.views[i]) dvk->vkDestroyImageView(device, importedDepth.views[i], nullptr);
            if (importedDepth.images[i]) dvk->vkDestroyImage(device, importedDepth.images[i], nullptr);
            if (importedDepth.mems[i]) dvk->vkFreeMemory(device, importedDepth.mems[i], nullptr);
            importedDepth.views[i] = VK_NULL_HANDLE;
            importedDepth.images[i] = VK_NULL_HANDLE;
            importedDepth.mems[i] = VK_NULL_HANDLE;
        }
        if (importedDepth.semaphore) {
            dvk->vkDestroySemaphore(device, importedDepth.semaphore, nullptr);
            importedDepth.semaphore = VK_NULL_HANDLE;
        }
        importedDepth.epoch = 0;
        importedDepth.width = 0;
        importedDepth.height = 0;
    }

    bool ensureImportedDepth(const capture_v4_bridge::DepthScratchSnapshot& snap) noexcept {
        if (importedDepth.epoch == snap.scratchEpoch && importedDepth.width == snap.width &&
            importedDepth.height == snap.height && importedDepth.semaphore != VK_NULL_HANDLE) {
            return true;
        }
        for (auto& s : slots) {
            if (s.hasSubmitFencePending && s.submitFence) {
                dvk->vkWaitForFences(device, 1, &s.submitFence, VK_TRUE, 2000000000ULL);
                s.hasSubmitFencePending = false;
            }
        }
        destroyImportedDepth();

        HANDLE self = GetCurrentProcess();
        HANDLE dupSem = nullptr;
        HANDLE srcSem = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(snap.sharedSemaphoreHandle));
        if (!srcSem || !DuplicateHandle(self, srcSem, self, &dupSem, 0, FALSE,
                                        DUPLICATE_SAME_ACCESS) ||
            !dupSem) {
            return false;
        }

        VkSemaphoreTypeCreateInfo stci{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        stci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        sci.pNext = &stci;
        if (dvk->vkCreateSemaphore(device, &sci, nullptr, &importedDepth.semaphore) != VK_SUCCESS) {
            CloseHandle(dupSem);
            destroyImportedDepth();
            return false;
        }
        VkImportSemaphoreWin32HandleInfoKHR iswi{
            VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
        iswi.semaphore = importedDepth.semaphore;
        iswi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        iswi.handle = dupSem;
        const VkResult impSemRes = fnImportSem(device, &iswi);
        CloseHandle(dupSem);
        if (impSemRes != VK_SUCCESS) {
            destroyImportedDepth();
            return false;
        }

        for (size_t i = 0; i < 2; ++i) {
            HANDLE srcImg =
                reinterpret_cast<HANDLE>(static_cast<uintptr_t>(snap.sharedImageHandles[i]));
            HANDLE dupImg = nullptr;
            if (!srcImg || !DuplicateHandle(self, srcImg, self, &dupImg, 0, FALSE,
                                            DUPLICATE_SAME_ACCESS) ||
                !dupImg) {
                destroyImportedDepth();
                return false;
            }

            VkExternalMemoryImageCreateInfo extImg{
                VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
            extImg.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ici.pNext = &extImg;
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = VK_FORMAT_R32_SFLOAT;
            ici.extent = {snap.width, snap.height, 1};
            ici.mipLevels = 1;
            ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (dvk->vkCreateImage(device, &ici, nullptr, &importedDepth.images[i]) != VK_SUCCESS) {
                CloseHandle(dupImg);
                destroyImportedDepth();
                return false;
            }

            VkMemoryRequirements req{};
            dvk->vkGetImageMemoryRequirements(device, importedDepth.images[i], &req);
            // Per Vulkan spec (VUID-vkGetMemoryWin32HandlePropertiesKHR-handleType-00666),
            // vkGetMemoryWin32HandlePropertiesKHR must NOT be called with OPAQUE_WIN32_BIT.
            // Use the image's own memoryTypeBits directly for opaque Win32 imports.
            const uint32_t mt = findMemType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (mt == UINT32_MAX) {
                CloseHandle(dupImg);
                destroyImportedDepth();
                return false;
            }

            VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
            ded.image = importedDepth.images[i];
            VkImportMemoryWin32HandleInfoKHR imi{
                VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
            imi.pNext = &ded;
            imi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
            imi.handle = dupImg;
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.pNext = &imi;
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = mt;
            const VkResult memRes =
                dvk->vkAllocateMemory(device, &mai, nullptr, &importedDepth.mems[i]);
            CloseHandle(dupImg);
            if (memRes != VK_SUCCESS ||
                dvk->vkBindImageMemory(device, importedDepth.images[i], importedDepth.mems[i], 0) !=
                    VK_SUCCESS) {
                destroyImportedDepth();
                return false;
            }

            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = importedDepth.images[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = VK_FORMAT_R32_SFLOAT;
            ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (dvk->vkCreateImageView(device, &ivci, nullptr, &importedDepth.views[i]) !=
                VK_SUCCESS) {
                destroyImportedDepth();
                return false;
            }
        }

        importedDepth.epoch = snap.scratchEpoch;
        importedDepth.width = snap.width;
        importedDepth.height = snap.height;
        return true;
    }

    void destroyGlStaging() noexcept {
        if (glStaging.mapped && glStaging.bufferMem) {
            dvk->vkUnmapMemory(device, glStaging.bufferMem);
            glStaging.mapped = nullptr;
        }
        if (glStaging.view) dvk->vkDestroyImageView(device, glStaging.view, nullptr);
        if (glStaging.image) dvk->vkDestroyImage(device, glStaging.image, nullptr);
        if (glStaging.imageMem) dvk->vkFreeMemory(device, glStaging.imageMem, nullptr);
        if (glStaging.buffer) dvk->vkDestroyBuffer(device, glStaging.buffer, nullptr);
        if (glStaging.bufferMem) dvk->vkFreeMemory(device, glStaging.bufferMem, nullptr);
        glStaging = {};
    }

    bool ensureGlStaging(uint32_t width, uint32_t height) noexcept {
        if (glStaging.width == width && glStaging.height == height && glStaging.view &&
            glStaging.mapped) {
            return true;
        }
        destroyGlStaging();

        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = bytes;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (dvk->vkCreateBuffer(device, &bci, nullptr, &glStaging.buffer) != VK_SUCCESS) {
            destroyGlStaging();
            return false;
        }
        VkMemoryRequirements breq{};
        dvk->vkGetBufferMemoryRequirements(device, glStaging.buffer, &breq);
        const uint32_t bmt = findMemType(
            breq.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (bmt == UINT32_MAX) {
            destroyGlStaging();
            return false;
        }
        VkMemoryAllocateInfo bmai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        bmai.allocationSize = breq.size;
        bmai.memoryTypeIndex = bmt;
        if (dvk->vkAllocateMemory(device, &bmai, nullptr, &glStaging.bufferMem) != VK_SUCCESS ||
            dvk->vkBindBufferMemory(device, glStaging.buffer, glStaging.bufferMem, 0) !=
                VK_SUCCESS ||
            dvk->vkMapMemory(device, glStaging.bufferMem, 0, bytes, 0, &glStaging.mapped) !=
                VK_SUCCESS ||
            !glStaging.mapped) {
            destroyGlStaging();
            return false;
        }
        glStaging.mappedSize = bytes;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {width, height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (dvk->vkCreateImage(device, &ici, nullptr, &glStaging.image) != VK_SUCCESS) {
            destroyGlStaging();
            return false;
        }
        VkMemoryRequirements ireq{};
        dvk->vkGetImageMemoryRequirements(device, glStaging.image, &ireq);
        const uint32_t imt = findMemType(ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (imt == UINT32_MAX) {
            destroyGlStaging();
            return false;
        }
        VkMemoryAllocateInfo imai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        imai.allocationSize = ireq.size;
        imai.memoryTypeIndex = imt;
        if (dvk->vkAllocateMemory(device, &imai, nullptr, &glStaging.imageMem) != VK_SUCCESS ||
            dvk->vkBindImageMemory(device, glStaging.image, glStaging.imageMem, 0) != VK_SUCCESS) {
            destroyGlStaging();
            return false;
        }
        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = glStaging.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (dvk->vkCreateImageView(device, &ivci, nullptr, &glStaging.view) != VK_SUCCESS) {
            destroyGlStaging();
            return false;
        }

        glStaging.width = width;
        glStaging.height = height;
        return true;
    }

    int acquireFreeSlotIndex() noexcept {
        for (size_t i = 0; i < wire::kMaxPendingBundles; ++i) {
            Slot& s = slots[i];
            if (capture_v4_bridge::isSlotOccupied(static_cast<uint32_t>(i))) continue;
            if (s.publishedPending && s.retiredFence) {
                const uint64_t completed = s.retiredFence->GetCompletedValue();
                if (completed == UINT64_MAX) continue;
                // Consumer only sends Ack after GPU copy + retired signal complete.
                // Clear publishedPending once transport confirmed Ack (isSlotOccupied==false).
                s.publishedPending = false;
            }
            if (s.hasSubmitFencePending && s.submitFence) {
                if (dvk->vkGetFenceStatus(device, s.submitFence) != VK_SUCCESS) continue;
                s.hasSubmitFencePending = false;
            }
            return static_cast<int>(i);
        }
        return -1;
    }


    void present(const capture_v4_bridge::PresentColorRequest& req) noexcept {
        if (!capture_v4_bridge::isTransportActive()) {
            capture_v4_bridge::recordSkippedNoTransport();
            return;
        }
        if (req.width == 0 || req.height == 0 || req.width > 4096 || req.height > 4096) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        capture_v4_bridge::DepthScratchSnapshot depthSnap{};
        if (!capture_v4_bridge::getLatestDepthScratchSnapshot(&depthSnap)) {
            capture_v4_bridge::recordSkippedNoDepth();
            return;
        }

        const uint64_t nowNs = capture_v4_bridge::currentSteadyNs();
        constexpr uint64_t kMaxDepthAgeNs = 150000000ULL;  // 150 ms
        if (nowNs < depthSnap.steadyTimestampNs ||
            (nowNs - depthSnap.steadyTimestampNs) > kMaxDepthAgeNs) {
            capture_v4_bridge::recordSkippedNoDepth();
            return;
        }
        if (depthSnap.depthWriteDraws == 0 ||
            depthSnap.depthConvention == uint32_t(wire::DepthConvention::Unknown) ||
            depthSnap.luid != adapterLuidU64) {
            capture_v4_bridge::recordSkippedNoDepth();
            return;
        }

        const bool rotSwap = (req.zRotDeg == 90 || req.zRotDeg == 270);
        const uint32_t outW = rotSwap ? req.height : req.width;
        const uint32_t outH = rotSwap ? req.width : req.height;
        if (static_cast<uint64_t>(outW) * outH > static_cast<uint64_t>(3840) * 2160) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        if (depth_classifier::postRotationAspectMismatch(depthSnap.width, depthSnap.height, outW,
                                                         outH, req.zRotDeg) > 0.35f) {
            capture_v4_bridge::recordSkippedDepthAspect();
            return;
        }

        if (!ensureRing(outW, outH)) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }
        if (!ensureImportedDepth(depthSnap)) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        const int slotIdx = acquireFreeSlotIndex();
        if (slotIdx < 0) {
            capture_v4_bridge::recordSkippedBusySlots();
            return;
        }

        Slot& slot = slots[static_cast<size_t>(slotIdx)];
        const uint32_t scratchIdx = depthSnap.scratchSlot & 1u;

        std::unique_ptr<ColorBufferVkImageInfo> borrowedColor;
        VkImageView srcColorView = VK_NULL_HANDLE;
        VkImage srcColorImage = VK_NULL_HANDLE;
        if (req.isGlSource) {
            const size_t expectedBytes = static_cast<size_t>(req.width) * req.height * 4;
            if (!req.glPixels || req.glPixelsBytes < expectedBytes ||
                !ensureGlStaging(req.width, req.height)) {
                capture_v4_bridge::recordSkippedGpuError();
                return;
            }
            std::memcpy(glStaging.mapped, req.glPixels, expectedBytes);
            srcColorImage = glStaging.image;
            srcColorView = glStaging.view;
        } else {
            borrowedColor = emu.prepareColorBufferForDisplay(req.cbHandle);
            if (!borrowedColor || !borrowedColor->image || !borrowedColor->imageView) {
                capture_v4_bridge::recordSkippedGpuError();
                return;
            }
            srcColorImage = borrowedColor->image;
            srcColorView = borrowedColor->imageView;
        }

        if (dvk->vkResetFences(device, 1, &slot.submitFence) != VK_SUCCESS ||
            dvk->vkResetCommandBuffer(slot.cmd, 0) != VK_SUCCESS) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (dvk->vkBeginCommandBuffer(slot.cmd, &beginInfo) != VK_SUCCESS) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        if (req.isGlSource) {
            VkImageMemoryBarrier upBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            upBarrier.srcAccessMask = 0;
            upBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            upBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            upBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            upBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            upBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            upBarrier.image = glStaging.image;
            upBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            dvk->vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                      &upBarrier);

            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {req.width, req.height, 1};
            dvk->vkCmdCopyBufferToImage(slot.cmd, glStaging.buffer, glStaging.image,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

            upBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            upBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            upBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            upBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            dvk->vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                                      nullptr, 1, &upBarrier);
        } else {
            VkImageMemoryBarrier acquireColor{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            acquireColor.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
            acquireColor.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            acquireColor.oldLayout = borrowedColor->preBorrowLayout;
            acquireColor.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            acquireColor.srcQueueFamilyIndex =
                (borrowedColor->preBorrowQueueFamilyIndex == VK_QUEUE_FAMILY_EXTERNAL ||
                 borrowedColor->preBorrowQueueFamilyIndex == queueFamily)
                    ? borrowedColor->preBorrowQueueFamilyIndex
                    : VK_QUEUE_FAMILY_IGNORED;
            acquireColor.dstQueueFamilyIndex =
                (acquireColor.srcQueueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                    ? queueFamily
                    : VK_QUEUE_FAMILY_IGNORED;
            acquireColor.image = srcColorImage;
            acquireColor.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            dvk->vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                                      nullptr, 1, &acquireColor);
        }

        // Transition depth scratch and destination shared slots for compute
        VkImageMemoryBarrier compPre[3]{};
        compPre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        compPre[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        compPre[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        compPre[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        compPre[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        compPre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        compPre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        compPre[0].image = importedDepth.images[scratchIdx];
        compPre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        compPre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        compPre[1].srcAccessMask = 0;
        compPre[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        compPre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        compPre[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        compPre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        compPre[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        compPre[1].image = slot.color.vkImage;
        compPre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        compPre[2] = compPre[1];
        compPre[2].image = slot.depth.vkImage;
        dvk->vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                                  3, compPre);

        VkDescriptorImageInfo di[4]{};
        di[0] = {sampler, srcColorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        di[1] = {sampler, importedDepth.views[scratchIdx],
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        di[2] = {VK_NULL_HANDLE, slot.color.vkView, VK_IMAGE_LAYOUT_GENERAL};
        di[3] = {VK_NULL_HANDLE, slot.depth.vkView, VK_IMAGE_LAYOUT_GENERAL};

        VkWriteDescriptorSet writes[4]{};
        for (uint32_t j = 0; j < 4; ++j) {
            writes[j].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[j].dstSet = slot.ds;
            writes[j].dstBinding = j;
            writes[j].descriptorCount = 1;
            writes[j].descriptorType = (j < 2) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                               : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[j].pImageInfo = &di[j];
        }
        dvk->vkUpdateDescriptorSets(device, 4, writes, 0, nullptr);

        NormalizePushConstants pc{};
        pc.dstW = outW;
        pc.dstH = outH;
        pc.srcColorW = req.width;
        pc.srcColorH = req.height;
        pc.srcDepthW = depthSnap.width;
        pc.srcDepthH = depthSnap.height;
        pc.zRotDeg = req.zRotDeg;
        pc.flags = (req.isGlSource ? 1u : 0u) | (req.glBgraOrder ? 2u : 0u);

        dvk->vkCmdBindPipeline(slot.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        dvk->vkCmdBindDescriptorSets(slot.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1,
                                     &slot.ds, 0, nullptr);
        dvk->vkCmdPushConstants(slot.cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc),
                                &pc);
        dvk->vkCmdDispatch(slot.cmd, (outW + 7) / 8, (outH + 7) / 8, 1);

        // Release shared textures to D3D12 (SHADER_READ_ONLY_OPTIMAL + QUEUE_FAMILY_EXTERNAL)
        std::vector<VkImageMemoryBarrier> postBarriers;
        postBarriers.reserve(3);

        VkImageMemoryBarrier relOut{};
        relOut.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        relOut.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        relOut.dstAccessMask = 0;
        relOut.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        relOut.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        relOut.srcQueueFamilyIndex = queueFamily;
        relOut.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        relOut.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        relOut.image = slot.color.vkImage;
        postBarriers.push_back(relOut);
        relOut.image = slot.depth.vkImage;
        postBarriers.push_back(relOut);

        if (!req.isGlSource && borrowedColor) {
            VkImageMemoryBarrier relColor{};
            relColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            relColor.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            relColor.dstAccessMask = 0;
            relColor.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            relColor.newLayout = borrowedColor->postBorrowLayout;
            relColor.srcQueueFamilyIndex =
                (borrowedColor->postBorrowQueueFamilyIndex == VK_QUEUE_FAMILY_EXTERNAL ||
                 borrowedColor->postBorrowQueueFamilyIndex == queueFamily)
                    ? queueFamily
                    : VK_QUEUE_FAMILY_IGNORED;
            relColor.dstQueueFamilyIndex =
                (relColor.srcQueueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                    ? borrowedColor->postBorrowQueueFamilyIndex
                    : VK_QUEUE_FAMILY_IGNORED;
            relColor.image = srcColorImage;
            relColor.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            postBarriers.push_back(relColor);
        }

        dvk->vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                                  static_cast<uint32_t>(postBarriers.size()), postBarriers.data());

        if (dvk->vkEndCommandBuffer(slot.cmd) != VK_SUCCESS) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }

        const uint64_t readyValue = slot.nextValue;
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        VkTimelineSemaphoreSubmitInfo tsSi{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        tsSi.waitSemaphoreValueCount = 1;
        tsSi.pWaitSemaphoreValues = &depthSnap.timelineValue;
        tsSi.signalSemaphoreValueCount = 1;
        tsSi.pSignalSemaphoreValues = &readyValue;

        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.pNext = &tsSi;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &importedDepth.semaphore;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &slot.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &slot.readySem;

        VkResult subRes = VK_ERROR_UNKNOWN;
        {
            gfxstream::base::AutoLock qLock(*queueLock);
            subRes = dvk->vkQueueSubmit(queue, 1, &submit, slot.submitFence);
        }
        if (subRes != VK_SUCCESS) {
            capture_v4_bridge::recordSkippedGpuError();
            return;
        }
        slot.hasSubmitFencePending = true;
        slot.nextValue += 1;

        wire::Bundle bundle{};
        bundle.adapter = adapterLuidU64;
        bundle.width = outW;
        bundle.height = outH;
        bundle.sourceDepthWidth = depthSnap.width;
        bundle.sourceDepthHeight = depthSnap.height;
        bundle.depthWriteDraws = depthSnap.depthWriteDraws;
        bundle.slotIndex = static_cast<uint32_t>(slotIdx);
        bundle.flags = wire::ActualRenderExecution | wire::ActualAnbPost | wire::DepthKnown |
                       (depthSnap.depthClearObserved ? wire::DepthClearObserved : 0u);
        bundle.conventions.depth = static_cast<wire::DepthConvention>(depthSnap.depthConvention);

        bundle.provenance.deviceGeneration = depthSnap.deviceGeneration;
        bundle.provenance.queueGeneration = depthSnap.queueGeneration;
        bundle.provenance.submitSerial = depthSnap.submitSerial;
        bundle.provenance.commandBufferGeneration = depthSnap.commandBufferGeneration;
        bundle.provenance.recordingGeneration = depthSnap.recordingGeneration;
        bundle.provenance.depthImageGeneration = depthSnap.depthImageGeneration;
        bundle.provenance.colorImageGeneration =
            req.cbHandle != 0 ? (uint64_t(req.cbHandle) | (1ULL << 62)) : allocObjectId();
        if (bundle.provenance.colorImageGeneration == bundle.provenance.depthImageGeneration) {
            bundle.provenance.colorImageGeneration ^= 0x100000001ULL;
        }
        bundle.provenance.colorContentGeneration = req.postSerial;
        bundle.provenance.anbImageGeneration = req.anbImageGeneration;
        bundle.provenance.anbContentGeneration = req.anbContentGeneration;
        bundle.provenance.postSerial = req.postSerial;

        const uint64_t payloadBytes = static_cast<uint64_t>(outW) * outH * 4;
        bundle.resources[0].role = wire::Role::Color;
        bundle.resources[0].format = wire::Format::RGBA8Unorm;
        bundle.resources[0].object = {slot.color.objectId, slot.generation};
        bundle.resources[0].allocation = {slot.color.allocId, 1};
        bundle.resources[0].allocationBytes = slot.color.allocBytes;
        bundle.resources[0].payloadBytes = payloadBytes;

        bundle.resources[1].role = wire::Role::Depth;
        bundle.resources[1].format = wire::Format::R32Float;
        bundle.resources[1].object = {slot.depth.objectId, slot.generation};
        bundle.resources[1].allocation = {slot.depth.allocId, 1};
        bundle.resources[1].allocationBytes = slot.depth.allocBytes;
        bundle.resources[1].payloadBytes = payloadBytes;

        bundle.ready.object = {slot.readyObjId, slot.generation};
        bundle.ready.value = readyValue;

        bundle.retired.object = {slot.retiredObjId, slot.generation};
        bundle.retired.value = readyValue;

        if (!capture_v4_bridge::publishBundle(
                bundle, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot.color.handle.h)),
                static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot.depth.handle.h)),
                static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot.readyHandle.h)),
                static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot.retiredHandle.h)))) {
            capture_v4_bridge::recordSkippedBusySlots();
            return;
        }

        slot.pendingRetiredValue = readyValue;
        slot.publishedPending = true;
        capture_v4_bridge::recordPublished();
    }

    void destroy() noexcept {
        if (!dvk || !device) return;
        destroySlots();
        destroyImportedDepth();
        destroyGlStaging();
        if (dsPool) {
            dvk->vkDestroyDescriptorPool(device, dsPool, nullptr);
            dsPool = VK_NULL_HANDLE;
        }
        if (pipeline) {
            dvk->vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
        if (pipeLayout) {
            dvk->vkDestroyPipelineLayout(device, pipeLayout, nullptr);
            pipeLayout = VK_NULL_HANDLE;
        }
        if (dsLayout) {
            dvk->vkDestroyDescriptorSetLayout(device, dsLayout, nullptr);
            dsLayout = VK_NULL_HANDLE;
        }
        if (sampler) {
            dvk->vkDestroySampler(device, sampler, nullptr);
            sampler = VK_NULL_HANDLE;
        }
        d3dDevice.Reset();
    }
};
#endif  // _WIN32

CaptureV4Producer::CaptureV4Producer(VkEmulation& emulation) noexcept : mEmulation(emulation) {}

CaptureV4Producer::~CaptureV4Producer() noexcept { teardown(); }

bool CaptureV4Producer::init() noexcept {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(mMutex);
    if (mTornDown) return false;
    if (mInitialized) return true;
    // Defer D3D12 device and pipeline creation until the transport channel is
    // active and the first frame arrives in onPresent().
    mInitialized = true;
    capture_v4_bridge::registerProducerCallbacks(&CaptureV4Producer::onPresentStatic,
                                                 &CaptureV4Producer::onShutdownStatic, this);
    return true;
#else
    return false;
#endif
}

void CaptureV4Producer::teardown() noexcept {
#ifdef _WIN32
    std::unique_ptr<Impl> oldImpl;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mTornDown = true;
        mInitialized = false;
        oldImpl = std::move(mImpl);
    }
    capture_v4_bridge::unregisterProducerCallbacks(this);
    // oldImpl destructor destroys Vulkan/D3D12 objects outside mMutex.
#endif
}

void CaptureV4Producer::onPresent(const capture_v4_bridge::PresentColorRequest& req) noexcept {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mInitialized || mTornDown) return;
    if (!mImpl) {
        constexpr uint32_t kMaxInitAttempts = 3;
        constexpr uint64_t kInitRetryDelayNs = 5000000000ULL;  // 5 s
        const uint64_t nowNs = capture_v4_bridge::currentSteadyNs();
        if (mInitFailures >= kMaxInitAttempts || nowNs < mRetryInitAtNs) return;
        std::unique_ptr<Impl> impl(new (std::nothrow) Impl(mEmulation));
        if (!impl || !impl->init()) {
            ++mInitFailures;
            mRetryInitAtNs = nowNs + kInitRetryDelayNs;
            GFXSTREAM_WARNING("CaptureV4Producer initialization failed (attempt %u of %u).",
                              mInitFailures, kMaxInitAttempts);
            return;
        }
        mInitFailures = 0;
        mImpl = std::move(impl);
    }
    mImpl->present(req);
#else
    (void)req;
#endif
}

void CaptureV4Producer::onPresentStatic(const capture_v4_bridge::PresentColorRequest& req,
                                        void* userData) noexcept {
    if (userData) {
        static_cast<CaptureV4Producer*>(userData)->onPresent(req);
    }
}

void CaptureV4Producer::onShutdownStatic(void* /*userData*/) noexcept {
    // Transport already stopped; slot state will be re-used on next session or teardown.
}

}  // namespace gfxstream::host::vk
