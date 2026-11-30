#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <cstdlib>
#include <cstdio>

int main(int argc,char** argv) {
#if defined(_M_X64)
  if (argc!=3) return 1;
  const auto pid=static_cast<DWORD>(std::strtoul(argv[1],nullptr,10));
  const auto tid=static_cast<DWORD>(std::strtoul(argv[2],nullptr,10));
  const auto process=OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,pid);
  const auto thread=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,tid);
  if (!process || !thread || GetProcessIdOfThread(thread)!=pid) return 2;
  SymSetOptions(SYMOPT_NO_PROMPTS|SYMOPT_DEFERRED_LOADS|SYMOPT_UNDNAME);
  if (!SymInitialize(process,"",TRUE) || SuspendThread(thread)==DWORD(-1)) return 3;

  CONTEXT context{};
  context.ContextFlags=CONTEXT_FULL;
  if (!GetThreadContext(thread,&context)) {
    ResumeThread(thread);
    return 4;
  }
  STACKFRAME64 frame{};
  frame.AddrPC={context.Rip,0,AddrModeFlat};
  frame.AddrStack={context.Rsp,0,AddrModeFlat};
  frame.AddrFrame={context.Rbp,0,AddrModeFlat};
  DWORD64 addresses[48]{};
  unsigned count=1;
  addresses[0]=context.Rip;
  while (count<48 && StackWalk64(IMAGE_FILE_MACHINE_AMD64,process,thread,&frame,&context,nullptr,
                                 SymFunctionTableAccess64,SymGetModuleBase64,nullptr)) {
    const auto address=frame.AddrPC.Offset;
    if (!address) break;
    if (address!=addresses[count-1]) addresses[count++]=address;
    else if (count>1) break;
  }
  ResumeThread(thread);
  for (unsigned i=0;i<count;++i) {
    IMAGEHLP_MODULE64 module{};
    module.SizeOfStruct=sizeof(module);
    if (SymGetModuleInfo64(process,addresses[i],&module))
      std::printf("%u %s+0x%llx",i,module.ModuleName,addresses[i]-module.BaseOfImage);
    else std::printf("%u 0x%llx",i,addresses[i]);
    SYMBOL_INFO_PACKAGE info{};
    info.si.SizeOfStruct=sizeof(SYMBOL_INFO);
    info.si.MaxNameLen=sizeof(info.name);
    DWORD64 displacement=0;
    if (SymFromAddr(process,addresses[i],&displacement,&info.si))
      std::printf(" %s+0x%llx",info.si.Name,displacement);
    std::printf("\n");
  }
  SymCleanup(process);
  CloseHandle(thread);
  CloseHandle(process);
  return count>1 ? 0 : 5;
#else
  return 1;
#endif
}
