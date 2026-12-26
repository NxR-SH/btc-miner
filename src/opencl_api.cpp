#include "btcminer/opencl_api.hpp"

#include <string>
#include <type_traits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace btcminer::ocl {

namespace {
#ifdef _WIN32
HMODULE g_handle = nullptr;
void* sym(const char* name) {
    return g_handle ? reinterpret_cast<void*>(GetProcAddress(g_handle, name)) : nullptr;
}
#else
void* g_handle = nullptr;
void* sym(const char* name) {
    return g_handle ? dlsym(g_handle, name) : nullptr;
}
#endif
}  // namespace

PFN_clGetPlatformIDs GetPlatformIDs = nullptr;
PFN_clGetPlatformInfo GetPlatformInfo = nullptr;
PFN_clGetDeviceIDs GetDeviceIDs = nullptr;
PFN_clGetDeviceInfo GetDeviceInfo = nullptr;
PFN_clCreateContext CreateContext = nullptr;
PFN_clCreateCommandQueue CreateCommandQueue = nullptr;
PFN_clCreateBuffer CreateBuffer = nullptr;
PFN_clEnqueueWriteBuffer EnqueueWriteBuffer = nullptr;
PFN_clEnqueueReadBuffer EnqueueReadBuffer = nullptr;
PFN_clEnqueueNDRangeKernel EnqueueNDRangeKernel = nullptr;
PFN_clFinish Finish = nullptr;
PFN_clCreateProgramWithSource CreateProgramWithSource = nullptr;
PFN_clBuildProgram BuildProgram = nullptr;
PFN_clGetProgramBuildInfo GetProgramBuildInfo = nullptr;
PFN_clCreateKernel CreateKernel = nullptr;
PFN_clSetKernelArg SetKernelArg = nullptr;
PFN_clGetKernelWorkGroupInfo GetKernelWorkGroupInfo = nullptr;
PFN_clReleaseMemObject ReleaseMemObject = nullptr;
PFN_clReleaseKernel ReleaseKernel = nullptr;
PFN_clReleaseProgram ReleaseProgram = nullptr;
PFN_clReleaseCommandQueue ReleaseCommandQueue = nullptr;
PFN_clReleaseContext ReleaseContext = nullptr;

bool is_loaded() { return g_handle != nullptr; }

bool load(std::string* error) {
    if (g_handle) return true;

#ifdef _WIN32
    const char* candidates[] = {"OpenCL.dll"};
    for (const char* name : candidates) {
        g_handle = LoadLibraryA(name);
        if (g_handle) break;
    }
    if (!g_handle) {
        if (error) *error = "OpenCL.dll not found (install a GPU driver with OpenCL support)";
        return false;
    }
#else
    const char* candidates[] = {"libOpenCL.so.1", "libOpenCL.so"};
    for (const char* name : candidates) {
        g_handle = dlopen(name, RTLD_NOW | RTLD_GLOBAL);
        if (g_handle) break;
    }
    if (!g_handle) {
        if (error) *error = std::string("libOpenCL not found: ") + dlerror();
        return false;
    }
#endif

    bool ok = true;
    auto resolve = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(sym(name));
        if (!fn) ok = false;
    };

    resolve(GetPlatformIDs, "clGetPlatformIDs");
    resolve(GetPlatformInfo, "clGetPlatformInfo");
    resolve(GetDeviceIDs, "clGetDeviceIDs");
    resolve(GetDeviceInfo, "clGetDeviceInfo");
    resolve(CreateContext, "clCreateContext");
    resolve(CreateCommandQueue, "clCreateCommandQueue");
    resolve(CreateBuffer, "clCreateBuffer");
    resolve(EnqueueWriteBuffer, "clEnqueueWriteBuffer");
    resolve(EnqueueReadBuffer, "clEnqueueReadBuffer");
    resolve(EnqueueNDRangeKernel, "clEnqueueNDRangeKernel");
    resolve(Finish, "clFinish");
    resolve(CreateProgramWithSource, "clCreateProgramWithSource");
    resolve(BuildProgram, "clBuildProgram");
    resolve(GetProgramBuildInfo, "clGetProgramBuildInfo");
    resolve(CreateKernel, "clCreateKernel");
    resolve(SetKernelArg, "clSetKernelArg");
    resolve(GetKernelWorkGroupInfo, "clGetKernelWorkGroupInfo");
    resolve(ReleaseMemObject, "clReleaseMemObject");
    resolve(ReleaseKernel, "clReleaseKernel");
    resolve(ReleaseProgram, "clReleaseProgram");
    resolve(ReleaseCommandQueue, "clReleaseCommandQueue");
    resolve(ReleaseContext, "clReleaseContext");

    if (!ok) {
        if (error) *error = "OpenCL loader is missing one or more entry points";
        unload();
        return false;
    }
    return true;
}

void unload() {
    if (!g_handle) return;
#ifdef _WIN32
    FreeLibrary(g_handle);
#else
    dlclose(g_handle);
#endif
    g_handle = nullptr;
}

}  // namespace btcminer::ocl
