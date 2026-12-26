#pragma once

// Minimal OpenCL 1.2 API surface, loaded at runtime.
//
// Why dynamic loading instead of the official SDK headers?
//   - no OpenCL SDK / import library needed on Windows or Linux
//   - the binary runs on any machine with an ICD loader (OpenCL.dll /
//     libOpenCL.so) and degrades gracefully when no device is present
// The types below mirror the stable OpenCL C ABI; only the entry points we
// actually use are declared.

#include <cstddef>
#include <cstdint>
#include <string>

namespace btcminer::ocl {

using cl_int = int32_t;
using cl_uint = uint32_t;
using cl_ulong = uint64_t;
using cl_bool = cl_uint;
using cl_bitfield = cl_ulong;
using cl_device_type = cl_bitfield;
using cl_device_info = cl_uint;
using cl_platform_info = cl_uint;
using cl_context_properties = intptr_t;
using cl_command_queue_properties = cl_bitfield;
using cl_mem_flags = cl_bitfield;
using cl_program_build_info = cl_uint;
using cl_kernel_work_group_info = cl_uint;
using cl_ulong_ = cl_ulong;

struct _cl_platform_id;
struct _cl_device_id;
struct _cl_context;
struct _cl_command_queue;
struct _cl_mem;
struct _cl_program;
struct _cl_kernel;
struct _cl_event;

using cl_platform_id = _cl_platform_id*;
using cl_device_id = _cl_device_id*;
using cl_context = _cl_context*;
using cl_command_queue = _cl_command_queue*;
using cl_mem = _cl_mem*;
using cl_program = _cl_program*;
using cl_kernel = _cl_kernel*;
using cl_event = _cl_event*;

// --- Constants (values fixed by the specification) ---------------------------
inline constexpr cl_int CL_SUCCESS = 0;
inline constexpr cl_int CL_DEVICE_NOT_FOUND = -1;
inline constexpr cl_bool CL_TRUE = 1;
inline constexpr cl_device_type CL_DEVICE_TYPE_ALL = 0xFFFFFFFFu;
inline constexpr cl_device_type CL_DEVICE_TYPE_CPU = (1u << 1);
inline constexpr cl_device_type CL_DEVICE_TYPE_GPU = (1u << 2);
inline constexpr cl_device_type CL_DEVICE_TYPE_ACCELERATOR = (1u << 3);
inline constexpr cl_platform_info CL_PLATFORM_NAME = 0x0902;
inline constexpr cl_device_info CL_DEVICE_NAME = 0x102B;
inline constexpr cl_device_info CL_DEVICE_VENDOR = 0x102C;
inline constexpr cl_device_info CL_DEVICE_MAX_COMPUTE_UNITS = 0x1002;
inline constexpr cl_context_properties CL_CONTEXT_PLATFORM = 0x1084;
inline constexpr cl_mem_flags CL_MEM_READ_WRITE = (1u << 0);
inline constexpr cl_mem_flags CL_MEM_WRITE_ONLY = (1u << 1);
inline constexpr cl_mem_flags CL_MEM_READ_ONLY = (1u << 2);
inline constexpr cl_mem_flags CL_MEM_COPY_HOST_PTR = (1u << 5);
inline constexpr cl_program_build_info CL_PROGRAM_BUILD_LOG = 0x1183;

// --- Function pointer types --------------------------------------------------
using PFN_clGetPlatformIDs = cl_int (*)(cl_uint, cl_platform_id*, cl_uint*);
using PFN_clGetPlatformInfo = cl_int (*)(cl_platform_id, cl_platform_info, size_t,
                                         void*, size_t*);
using PFN_clGetDeviceIDs = cl_int (*)(cl_platform_id, cl_device_type, cl_uint,
                                      cl_device_id*, cl_uint*);
using PFN_clGetDeviceInfo = cl_int (*)(cl_device_id, cl_device_info, size_t, void*,
                                       size_t*);
using PFN_clCreateContext = cl_context (*)(const cl_context_properties*, cl_uint,
                                           const cl_device_id*,
                                           void (*)(const char*, const void*, size_t,
                                                   void*),
                                           void*, cl_int*);
using PFN_clCreateCommandQueue = cl_command_queue (*)(cl_context, cl_device_id,
                                                      cl_command_queue_properties,
                                                      cl_int*);
using PFN_clCreateBuffer = cl_mem (*)(cl_context, cl_mem_flags, size_t, void*,
                                      cl_int*);
using PFN_clEnqueueWriteBuffer = cl_int (*)(cl_command_queue, cl_mem, cl_bool,
                                            size_t, size_t, const void*, cl_uint,
                                            const cl_event*, cl_event*);
using PFN_clEnqueueReadBuffer = cl_int (*)(cl_command_queue, cl_mem, cl_bool,
                                           size_t, size_t, void*, cl_uint,
                                           const cl_event*, cl_event*);
using PFN_clEnqueueNDRangeKernel = cl_int (*)(cl_command_queue, cl_kernel, cl_uint,
                                              const size_t*, const size_t*,
                                              const size_t*, cl_uint,
                                              const cl_event*, cl_event*);
using PFN_clFinish = cl_int (*)(cl_command_queue);
using PFN_clCreateProgramWithSource = cl_program (*)(cl_context, cl_uint,
                                                     const char**, const size_t*,
                                                     cl_int*);
using PFN_clBuildProgram = cl_int (*)(cl_program, cl_uint, const cl_device_id*,
                                      const char*, void (*)(cl_program, void*),
                                      void*);
using PFN_clGetProgramBuildInfo = cl_int (*)(cl_program, cl_device_id,
                                             cl_program_build_info, size_t, void*,
                                             size_t*);
using PFN_clCreateKernel = cl_kernel (*)(cl_program, const char*, cl_int*);
using PFN_clSetKernelArg = cl_int (*)(cl_kernel, cl_uint, size_t, const void*);
using PFN_clGetKernelWorkGroupInfo = cl_int (*)(cl_kernel, cl_device_id,
                                                cl_kernel_work_group_info, size_t,
                                                void*, size_t*);
using PFN_clReleaseMemObject = cl_int (*)(cl_mem);
using PFN_clReleaseKernel = cl_int (*)(cl_kernel);
using PFN_clReleaseProgram = cl_int (*)(cl_program);
using PFN_clReleaseCommandQueue = cl_int (*)(cl_command_queue);
using PFN_clReleaseContext = cl_int (*)(cl_context);

// --- Loader ------------------------------------------------------------------
// Loads the ICD library and resolves every symbol above.
// Returns false and fills `error` when the loader or a symbol is missing.
bool load(std::string* error);
void unload();
bool is_loaded();

// Entry points (valid only when is_loaded() is true).
extern PFN_clGetPlatformIDs GetPlatformIDs;
extern PFN_clGetPlatformInfo GetPlatformInfo;
extern PFN_clGetDeviceIDs GetDeviceIDs;
extern PFN_clGetDeviceInfo GetDeviceInfo;
extern PFN_clCreateContext CreateContext;
extern PFN_clCreateCommandQueue CreateCommandQueue;
extern PFN_clCreateBuffer CreateBuffer;
extern PFN_clEnqueueWriteBuffer EnqueueWriteBuffer;
extern PFN_clEnqueueReadBuffer EnqueueReadBuffer;
extern PFN_clEnqueueNDRangeKernel EnqueueNDRangeKernel;
extern PFN_clFinish Finish;
extern PFN_clCreateProgramWithSource CreateProgramWithSource;
extern PFN_clBuildProgram BuildProgram;
extern PFN_clGetProgramBuildInfo GetProgramBuildInfo;
extern PFN_clCreateKernel CreateKernel;
extern PFN_clSetKernelArg SetKernelArg;
extern PFN_clGetKernelWorkGroupInfo GetKernelWorkGroupInfo;
extern PFN_clReleaseMemObject ReleaseMemObject;
extern PFN_clReleaseKernel ReleaseKernel;
extern PFN_clReleaseProgram ReleaseProgram;
extern PFN_clReleaseCommandQueue ReleaseCommandQueue;
extern PFN_clReleaseContext ReleaseContext;

}  // namespace btcminer::ocl
