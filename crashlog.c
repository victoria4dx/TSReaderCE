// crashlog.c - optional first-chance crash logger for debugging builds without a debugger.
// Enabled only when the environment variable TSREADER_CRASHLOG names an output file. On an access
// violation it appends the faulting EIP, the return address at ESP and an EBP frame walk, as
// offsets from TSReaderPro.exe's image base, so they can be looked up in TSReaderPro.map.

#include <windows.h>
#include <stdio.h>

static char g_szCrashLog[MAX_PATH];

static void LogAddress(FILE * f, const char * szLabel, DWORD dwAddress)
{
	DWORD dwBase = (DWORD) GetModuleHandle(NULL);
	MEMORY_BASIC_INFORMATION mbi;
	char szModule[MAX_PATH] = "?";

	if (VirtualQuery((LPCVOID) dwAddress, &mbi, sizeof(mbi)) && mbi.AllocationBase)
		GetModuleFileNameA((HMODULE) mbi.AllocationBase, szModule, sizeof(szModule));
	fprintf(f, "%s %08lx  rva %08lx  %s\n", szLabel, dwAddress,
			(mbi.AllocationBase ? dwAddress - (DWORD) mbi.AllocationBase : 0), szModule);
	(void) dwBase;
}

static LONG CALLBACK CrashLogHandler(PEXCEPTION_POINTERS pExceptionInfo)
{
	DWORD dwCode = pExceptionInfo->ExceptionRecord->ExceptionCode;

	if (dwCode == EXCEPTION_ACCESS_VIOLATION || dwCode == EXCEPTION_ILLEGAL_INSTRUCTION || dwCode == EXCEPTION_STACK_OVERFLOW)
	{
		FILE * f = fopen(g_szCrashLog, "a");
		if (f)
		{
			PCONTEXT c = pExceptionInfo->ContextRecord;
			DWORD * pFrame = (DWORD *) c->Ebp;
			int i;

			fprintf(f, "=== exception %08lx thread %lu\n", dwCode, GetCurrentThreadId());
			LogAddress(f, "EIP   ", c->Eip);
			if (dwCode == EXCEPTION_ACCESS_VIOLATION)
				fprintf(f, "%s address %08lx\n", pExceptionInfo->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
						(DWORD) pExceptionInfo->ExceptionRecord->ExceptionInformation[1]);
			fprintf(f, "eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx\n",
					c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
			if (!IsBadReadPtr((void *) c->Esp, 16))
			{
				for (i = 0; i < 4; i++)
					LogAddress(f, "[ESP]", ((DWORD *) c->Esp)[i]);
			}
			for (i = 0; i < 24 && pFrame && !IsBadReadPtr(pFrame, 8); i++)
			{
				LogAddress(f, "frame ", pFrame[1]);
				if ((DWORD *) pFrame[0] <= pFrame)
					break;
				pFrame = (DWORD *) pFrame[0];
			}
			fclose(f);
		}
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashLogger(void)
{
	if (GetEnvironmentVariableA("TSREADER_CRASHLOG", g_szCrashLog, sizeof(g_szCrashLog)) > 0)
		AddVectoredExceptionHandler(1, CrashLogHandler);
}
