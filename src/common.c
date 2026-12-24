#include "q_shared.h"
#include "qcommon_io.h"
#include "qcommon_parsecmdline.h"
#include "qcommon_logprint.h"
#include "sys_cod4defs.h"
#include "cvar.h"
#include "filesystem.h"
#include "qcommon_mem.h"
#include "q_platform.h"
#include "sys_main.h"
#include "sys_thread.h"
#include "qcommon.h"
#include "cmd.h"
#include "sys_net.h"
#include "xassets.h"
#include "plugin_handler.h"
#include "misc.h"
#include "scr_vm.h"
#include "netchan.h"
#include "server.h"
#include "nvconfig.h"
#include "hl2rcon.h"
#include "sv_auth.h"
#include "punkbuster.h"
#include "sec_common.h"
#include "httpftp.h"
#include "huffman.h"
#include "sapi.h"
#include "dobj.h"
#include "xassets/extractor.h"
#include "bg_public.h"
#include "cscr_stringlist.h"
#include "physicalmemory.h"
#include "win_localize.h"
#include "null_client.h"
#include "db_load.h"

#include <string.h>
#include <setjmp.h>
#include <stdarg.h>
#include <time.h>
#include <ctype.h>

unsigned long long com_uFrameTime = 0;
unsigned long long com_frameTime = 0;

cvar_t* com_version;
cvar_t* com_shortversion;
cvar_t* com_dedicated;
cvar_t* com_timescale;
cvar_t* com_fixedtime;
cvar_t* com_maxFrameTime;
cvar_t* com_animCheck;
cvar_t* com_frameStats;
cvar_t* useFastFile;
cvar_t* com_developer;
cvar_t* com_developer_script;
cvar_t* com_logfile;
cvar_t* com_sv_running;
cvar_t* com_securemodevar;
unsigned int com_expectedHunkUsage; // for map loading progress
qboolean com_fixedConsolePosition;
qboolean com_securemode;

char com_errorMessage[MAXPRINTMSG];
qboolean com_errorEntered;
qboolean com_fullyInitialized = qfalse;
qboolean com_missingAssetOpenFailed;

static int watchdog_timer;
void Com_WriteConfig_f(void);
void Com_WriteConfiguration(void);
void* Debug_HitchWatchdog(void*);
void Com_DownloadAndExecGlobalConfig();
/*

EVENT LOOP

*/
typedef union
{
	float f;
	char c;
	int i;
	qboolean b;
	byte by;
	void* p;
} universalArg_t;

typedef struct
{
	int evTime;
	sysEventType_t evType;
	int evValue, evValue2;
	int evPtrLength; // bytes of data pointed to by evPtr, for journaling
	void* evPtr;	 // this must be manually freed if not NULL
} sysEvent_t;

#define MAX_QUEUED_EVENTS 256
#define MASK_QUEUED_EVENTS (MAX_QUEUED_EVENTS - 1)

static sysEvent_t eventQueue[MAX_QUEUED_EVENTS];
static int eventHead = 0;
static int eventTail = 0;

void CCS_InitConstantConfigStrings();
void Com_ShutdownDObj();
void DObjShutdown();
void XAnimShutdown();
void Com_ShutdownWorld();
void CM_Shutdown();
void Init_Watchdog();

struct hunkUsed_t
{
	int permanent;
	int temp;
};
extern struct hunkUsed_t hunk_high;
extern struct hunkUsed_t hunk_low;
extern int s_hunkTotal;

void HunkAvailMemDebug()
{
	Com_Printf(CON_CHANNEL_CLIENT, "Hunk available: %d, Hunk total: %d\n",
		(s_hunkTotal - hunk_high.temp + hunk_low.temp) / (1024 * 1024), s_hunkTotal / (1024 * 1024));
}

void Com_InitEventQueue()
{
	// bk000306 - clear eventqueue
	memset(eventQueue, 0, MAX_QUEUED_EVENTS * sizeof(sysEvent_t));
}

/*
Com_QueueEvent

A time of 0 will get the current time
Ptr should either be null, or point to a block of data that can
be freed by the game later.
*/
void Com_QueueEvent(int time, sysEventType_t type, int value, int value2, int ptrLength, void* ptr)
{
	sysEvent_t* ev;

	ev = &eventQueue[eventHead & MASK_QUEUED_EVENTS];

	if (eventHead - eventTail >= MAX_QUEUED_EVENTS)
	{
		Com_PrintWarning(CON_CHANNEL_SYSTEM, "Com_QueueEvent: overflow\n");
		// we are discarding an event, but don't leak memory
		if (ev->evPtr)
		{
			Z_Free(ev->evPtr);
		}
		eventTail++;
	}

	eventHead++;

	if (time == 0)
	{
		time = Sys_Milliseconds();
	}

	ev->evTime = time;
	ev->evType = type;
	ev->evValue = value;
	ev->evValue2 = value2;
	ev->evPtrLength = ptrLength;
	ev->evPtr = ptr;
}

/*
Com_GetSystemEvent

*/
sysEvent_t* Com_GetSystemEvent(void)
{
	char* s;
	// return if we have data

	if (eventHead > eventTail)
	{
		eventTail++;
		return &eventQueue[(eventTail - 1) & MASK_QUEUED_EVENTS];
	}

	Sys_EventLoop();

	// check for console commands
	s = Sys_ConsoleInput();
	if (s)
	{
		char* b;
		int len;

		len = strlen(s) + 1;
		b = S_Malloc(len);
		strcpy(b, s);
		Com_QueueEvent(0, SE_CONSOLE, 0, 0, len, b);
	}

	// return if we have data
	if (eventHead > eventTail)
	{
		eventTail++;
		return &eventQueue[(eventTail - 1) & MASK_QUEUED_EVENTS];
	}

	// create an empty event to return
	return NULL;
}

/*
Com_EventLoop

Returns last event time
*/
void Com_EventLoop(void)
{
	sysEvent_t* ev;

	while (1)
	{
		ev = Com_GetSystemEvent();

		// if no more events are available
		if (!ev)
		{
			break;
		}
		switch (ev->evType)
		{
		case SE_CONSOLE:
			Cbuf_AddText((char*)ev->evPtr);
			Cbuf_AddText("\n");
			break;
		default:
			Com_Error(ERR_FATAL, "Com_EventLoop: bad event type %i", ev->evType);
			break;
		}
		// free any block data
		if (ev->evPtr)
		{
			Z_Free(ev->evPtr);
		}
	}
}

int Com_IsDeveloper()
{
	if (com_developer && com_developer->integer)
		return com_developer->integer;

	return 0;
}

/*
Com_Error_f

Just throw a fatal error to
test error shutdown procedures
*/
static void Com_Error_f(void)
{
	if (Cmd_Argc() > 1)
	{
		Com_Error(ERR_DROP, "Testing drop error");
	}
	else
	{
		Com_Error(ERR_FATAL, "Testing fatal error");
	}
}

/*
Com_Freeze_f

Just freeze in place for a given number of seconds to test
error recovery
*/
static void Com_Freeze_f(void)
{
	float s;
	int start, now;

	if (Cmd_Argc() != 2)
	{
		Com_Printf(CON_CHANNEL_SYSTEM, "freeze <seconds>\n");
		return;
	}
	s = atof(Cmd_Argv(1));

	start = Sys_Milliseconds();

	while (1)
	{
		now = Sys_Milliseconds();
		if ((now - start) * 0.001 > s)
		{
			break;
		}
	}
}

/*
Com_Crash_f

A way to force a bus error for development reasons
*/
static void Com_Crash_f(void)
{
	*(int*)0 = 0x12345678;
}

/*
Com_RandomBytes

fills string array with len radom bytes, peferably from the OS randomizer
*/
void Com_RandomBytes(byte* string, int len)
{
	int i;

	if (Sys_RandomBytes(string, len))
		return;

	Com_Printf(CON_CHANNEL_SYSTEM, "Com_RandomBytes: using weak randomization\n");
	for (i = 0; i < len; i++)
		string[i] = (unsigned char)(rand() % 255);
}

/*
Com_Random

Works as 'Com_RandomBytes' but returns integer.
*/
int Com_RandomInt()
{
	int res;
	Com_RandomBytes((byte*)&res, sizeof(int));
	return res;
}

int Com_HashKey(char* string, int maxlen)
{
	int register hash, i;

	hash = 0;
	for (i = 0; i < maxlen && string[i] != '\0'; i++)
	{
		hash += string[i] * (119 + i);
	}
	hash = (hash ^ (hash >> 10) ^ (hash >> 20));
	return hash;
}

/*
Com_Quit_f

Both client and server can use this, and it will
do the apropriate things.
*/
void Com_Quit_f(void)
{
	Com_Printf(CON_CHANNEL_SYSTEM, "quitting...\n");
	Sys_BeginShutdownWatchdog();

	// don't try to shutdown if we are in a recursive error
	PHandler_Event(PLUGINS_ONTERMINATE, NULL); // Notify all plugins to hold and stop threads now

	Com_Printf(CON_CHANNEL_SYSTEM, "All plugins have terminated\n");

	//	Sys_EnterCriticalSection( CRITSECT_COM_ERROR );

	Scr_Cleanup();
	GScr_Shutdown();

	SV_SApiShutdown();

	if (!com_errorEntered)
	{
		// Some VMs might execute "quit" command directly,
		// which would trigger an unload of active VM error.
		// Sys_Quit will kill this process anyways, so
		// a corrupt call stack makes no difference
		Hunk_ClearTempMemory();
		Hunk_ClearTempMemoryHigh();
		SV_Shutdown("EXE_SERVERQUIT");
		Com_Close();

		Com_CloseLogFiles();

		FS_Shutdown(qtrue);

		FS_ShutdownIwdPureCheckReferences();
		FS_ShutdownServerIwdNames();
		FS_ShutdownServerReferencedIwds();
		FS_ShutdownServerReferencedFFs();

		NET_Shutdown();
	}

	SR_Shutdown();

	// Sys_LeaveCriticalSection( CRITSECT_COM_ERROR );
	Sys_Quit();
}

// Eight buckets for each power of two microseconds, so a percentile is at most an eighth too high.
#define FRAMESTATS_BUCKETS 256

typedef struct
{
	const char* name;
	unsigned int limit;
	unsigned int buckets[FRAMESTATS_BUCKETS];
	unsigned int count;
	unsigned int over;
	unsigned int max;
} frameStats_t;

// The work is what the main thread did for a server frame, without its sleep and the packets that ended it. The gap is
// the time from the start of one server frame to the next with everything in it, which is what the players feel.
static frameStats_t frameWork = { "work", 50 };
static frameStats_t frameGap = { "gap", 100 };
static unsigned int framePending;
static unsigned long long frameLast;

static void Com_FrameStatsAdd(frameStats_t* stats, unsigned int usec)
{
	const int shift = usec < 16 ? 0 : 28 - __builtin_clz(usec);

	stats->buckets[shift * 8 + (usec >> shift)]++;
	stats->count++;
	if (usec > stats->limit * 1000)
		stats->over++;
	if (usec > stats->max)
		stats->max = usec;
}

static float Com_FrameStatsPercentile(const frameStats_t* stats, float percent)
{
	const unsigned int rank = stats->count * (percent / 100);
	unsigned int seen = 0;
	int i;

	for (i = 0; i < FRAMESTATS_BUCKETS; i++)
	{
		seen += stats->buckets[i];
		if (seen > rank)
			break;
	}
	const int shift = i < 16 ? 0 : i / 8 - 1;
	const unsigned int top = (i - shift * 8 + 1) << shift;
	return (top < stats->max ? top : stats->max) / 1000.0f;
}

// Prints the times since the last reset, in milliseconds.
static void Com_FrameStats_f(void)
{
	frameStats_t* all[] = { &frameWork, &frameGap };
	int i;

	for (i = 0; i < ARRAY_COUNT(all); i++)
	{
		if (Cmd_Argc() > 1)
		{
			memset(all[i]->buckets, 0, sizeof(all[i]->buckets));
			all[i]->count = all[i]->over = all[i]->max = 0;
			frameLast = 0;
			continue;
		}
		Com_Printf(CON_CHANNEL_SYSTEM,
			"framestats %s: frames %u median %.3f p99 %.3f p99.9 %.3f max %.3f over %u ms %u\n", all[i]->name,
			all[i]->count, Com_FrameStatsPercentile(all[i], 50), Com_FrameStatsPercentile(all[i], 99),
			Com_FrameStatsPercentile(all[i], 99.9f), all[i]->max / 1000.0f, all[i]->limit, all[i]->over);
	}
}

static void Com_FrameStatsEnd(void)
{
	Com_FrameStatsAdd(&frameWork, framePending + (unsigned int)(Sys_MicrosecondsLong() - com_uFrameTime));
	framePending = 0;

	if (frameLast)
		Com_FrameStatsAdd(&frameGap, com_uFrameTime - frameLast);
	frameLast = com_uFrameTime;
}

static void Com_InitCvars(void)
{
	static const char* dedicatedEnum[] = { "listen server", "dedicated LAN server", "dedicated internet server", NULL };
	static const char* logfileEnum[] = { "disabled", "async file write", "sync file write", NULL };
	mvabuf;

	char* s;

	com_dedicated = Cvar_RegisterEnum("dedicated", dedicatedEnum, 2, CVAR_INIT, "True if this is a dedicated server");
	com_timescale =
		Cvar_RegisterFloat("timescale", 1.0, 0.0, 1000.0, CVAR_CHEAT | CVAR_SYSTEMINFO, "Scale time of each frame");
	com_fixedtime = Cvar_RegisterInt("fixedtime", 0, 0, 1000, 0x80, "Use a fixed time rate for each frame");
	com_maxFrameTime = Cvar_RegisterInt("com_maxFrameTime", 100, 50, 1000, 0,
		"Time slows down if a frame takes longer than this many milliseconds");
	com_animCheck = Cvar_RegisterBool("com_animCheck", qfalse, 0, "Check anim tree");
	com_frameStats = Cvar_RegisterBool("com_frameStats", qfalse, 0, "Time each server frame, see the framestats command");
	s = va("%s %s %s build %i %s", GAME_STRING, Q3_VERSION, PLATFORM_STRING, Sys_GetBuild(), __DATE__);

	com_version = Cvar_RegisterString("version", s, CVAR_ROM | CVAR_SERVERINFO, "Game version");
	com_shortversion =
		Cvar_RegisterString("shortversion", Q3_VERSION, CVAR_ROM | CVAR_SERVERINFO, "Short game version");

	Cvar_RegisterInt("build", Sys_GetBuild(), Sys_GetBuild(), Sys_GetBuild(), CVAR_ROM | CVAR_SERVERINFO,
		"Count of SCM commits since project has been started");
	Cvar_RegisterString("branch", Sys_GetBranch(), CVAR_ROM | CVAR_SERVERINFO, "Name of SCM branch");
	Cvar_RegisterString("revision", Sys_GetRevision(), CVAR_ROM | CVAR_SERVERINFO, "Hash of SCM revision");
	useFastFile = Cvar_RegisterBool("useFastFiles", qtrue, 16, "Enables loading data from fast files");
	// MasterServer
	// AuthServer
	// MasterServerPort
	// AuthServerPort
	com_developer = Cvar_RegisterInt("developer", 0, 0, 2, 0, "Enable development options");
	com_developer_script = Cvar_RegisterBool("developer_script", qfalse, 16, "Enable developer script comments");
	com_logfile = Cvar_RegisterEnum("logfile", logfileEnum, 0, 0, "Write to logfile");
	com_logrcon = Cvar_RegisterBool("logrcon", 0, 0, "Write response of rcon commands to logfile");
	com_sv_running = Cvar_RegisterBool("sv_running", qfalse, 64, "Server is running");
	com_securemodevar = Cvar_RegisterBool("securemode", qfalse, CVAR_INIT,
		"CoD4 runs in secure mode which restricts execution of external scripts/programs and loading of unauthorized "
		"shared libraries/plugins. This is recommended in a shared hosting environment");
	com_securemode = com_securemodevar->boolean;
}

/*
Com_Init

The games main initialization
*/
void Com_Init(char* commandLine)
{
	mvabuf;

	unsigned int qport;

	jmp_buf* abortframe = (jmp_buf*)Sys_GetValue(2);

	if (setjmp(*abortframe))
		Sys_Error(va("Error during Initialization:\n%s\n", com_errorMessage));
	if (com_errorEntered)
		Com_Error(ERR_FATAL, "Recursive error");

	Com_Printf(CON_CHANNEL_SYSTEM, "%s %s %s build %i %s\n", GAME_STRING, Q3_VERSION, PLATFORM_STRING, Sys_GetBuild(),
		__DATE__);

	Cbuf_Init();
	Cmd_Init();
	Com_InitEventQueue();
	Com_ParseCommandLine(commandLine);
	Com_StartupVariable(NULL);
	Com_InitCvars();

	Cvar_Init();
	Sec_Init();
	Com_InitZoneMemory();
	FS_InitCvars();
	Sys_Init();
	NET_Init();

	Com_DownloadAndExecGlobalConfig();
	FS_InitFilesystem();
	Win_InitLocalization();

	if (FS_SV_FileExists("securemode"))
		com_securemode = qtrue;

	Cbuf_AddText("exec default_mp.cfg\n");
	Cbuf_Execute();

	if (com_securemode)
	{
		Cvar_SetStringByName("sv_democompletedCmd", "");
		Cvar_SetStringByName("sv_mapDownloadCompletedCmd", "");
		Cvar_SetStringByName("sv_screenshotArrivedCmd", "");
		Cvar_SetBool(com_securemodevar, qtrue);
		Com_Printf(CON_CHANNEL_SYSTEM, "Info: SecureMode is enabled on this server!\n");
	}
	Com_StartupVariable(NULL);
	Cvar_RegisterString("_CoD4 X Site", "http://cod4x.ovh", CVAR_ROM | CVAR_SERVERINFO, "");
	cvar_modifiedFlags &= ~CVAR_ARCHIVE;

	if (com_developer && com_developer->integer)
	{
		Cmd_AddCommand("error", Com_Error_f);
		Cmd_AddCommand("crash", Com_Crash_f);
		Cmd_AddCommand("sv_freeze", Com_Freeze_f);
		add_extractor_console_commands();
	}
	Cmd_AddCommand("quit", Com_Quit_f);
	Cmd_AddCommand("writeconfig", Com_WriteConfig_f);
	Cmd_AddCommand("framestats", Com_FrameStats_f);

	Com_UpdateRealtime();
	PMem_Init();

	Com_RandomBytes((byte*)&qport, sizeof(int));
	Netchan_Init(qport);
	Huffman_InitMain();

	PHandler_Init();
	SV_Init();

	com_frameTime = Sys_Milliseconds();

	NV_LoadConfig();
	Cbuf_Execute();
	HL2Rcon_Init();
	Auth_Init();
	AddRedirectLocations();

	int msec = 0;

	SL_Init();
	Swap_Init();
	CCS_InitConstantConfigStrings();

	if (useFastFile->boolean)
	{
		PMem_Init();
		DB_SetInitializing(qtrue);

		Com_Printf(CON_CHANNEL_SYSTEM, "begin $init\n");
		msec = Sys_Milliseconds();

		PMem_BeginAlloc("$init", qtrue, TRACK_MISC);
		DB_InitThread();
	}
	if (!useFastFile->boolean)
		SEH_UpdateLanguageInfo();

	Com_InitHunkMemory();
	Hunk_InitDebugMemory();
	Scr_InitVariables();
	Scr_Init();

	Scr_Settings(com_logfile->integer || com_developer->integer, com_developer_script->integer, com_developer->integer);

	XAnimInit();
	DObjInit();

	PMem_EndAlloc("$init", qtrue);
	DB_SetInitializing(qfalse);
	Com_Printf(CON_CHANNEL_SYSTEM, "end $init %d ms\n", Sys_Milliseconds() - msec);

	SV_RemoteCmdInit();

	if (useFastFile->boolean)
		R_Init();

	Com_InitParse();

#ifdef PUNKBUSTER
	Com_AddRedirect(PbCaptureConsoleOutput_wrapper);
	if (!PbServerInitialize())
		Com_Printf(CON_CHANNEL_SYSTEM, "Unable to initialize PunkBuster.  PunkBuster is disabled.\n");
#endif
	Com_Printf(CON_CHANNEL_SYSTEM, "--- Common Initialization Complete ---\n");

	HunkAvailMemDebug();
	com_fullyInitialized = qtrue;
	Com_AddStartupCommands();

	abortframe = (jmp_buf*)Sys_GetValue(2);
	if (setjmp(*abortframe))
		Sys_Error(va("Error during Initialization:\n%s\n", com_errorMessage));

	CM_DebugInit();

	SR_Initialize();
}

unsigned int Com_ModifyUsec(unsigned int usec)
{
	int clampTime;

	//
	// modify time for debugging values
	//
	if (com_fixedtime->integer)
	{
		usec = com_fixedtime->integer * 1000;
	}
	else if (com_timescale->value)
	{
		usec *= com_timescale->value;
	}

	// don't let it scale below 1 usec
	if (usec < 1 && com_timescale->value)
	{
		usec = 1;
	}

	if (com_dedicated->integer)
	{
		// dedicated servers don't want to clamp for a much longer
		// period, because it would mess up all the client's views
		// of time.
#ifdef _LAGDEBUG
		if (usec > 280000)
#else
		if (usec > 500000)
#endif
		{
			Com_Printf(CON_CHANNEL_SYSTEM, "^5Hitch warning: %i msec frame time\n", usec / 1000);
#ifdef _LAGDEBUG
			Com_DPrintfLogfile("^5Hitch warning: %i msec frame time\n", usec / 1000);
#endif
		}
		clampTime = 5000000;
	}
	else if (!com_sv_running->boolean)
	{
		// clients of remote servers do not want to clamp time, because
		// it would skew their view of the server's time temporarily
		clampTime = 5000000;
	}
	else
	{
		// for local single player gaming
		// we may want to clamp the time to prevent players from
		// flying off edges when something hitches.
		clampTime = 200000;
	}

	if (usec > clampTime)
	{
		usec = clampTime;
	}

	return usec;
}

static time_t realtime;

time_t Com_GetRealtime()
{
	return realtime;
}

void Com_UpdateRealtime()
{
	time(&realtime);
}

__optimize3 void Com_Frame(void)
{
	unsigned int usec;
	static unsigned long long lastTime;
	static unsigned int com_frameNumber;

	jmp_buf* abortframe = (jmp_buf*)Sys_GetValue(2);

	if (setjmp(*abortframe))
	{
		/* Invokes Com_Error if needed */
		Sys_EnterCriticalSection(CRITSECT_COM_ERROR);
		if (Com_InError() == qtrue)
		{
			Com_Error(0, "Error Cleanup");
		}
		Sys_LeaveCriticalSection(CRITSECT_COM_ERROR);
	}
	//
	// main event loop
	//
#ifdef TIMEDEBUG

	int timeBeforeFirstEvents = 0;
	int timeBeforeServer = 0;
	int timeBeforeEvents = 0;
	int timeBeforeClient = 0;
	int timeAfter = 0;

	if (com_speeds->integer)
	{
		timeBeforeFirstEvents = Sys_Milliseconds();
	}
#endif
	// Figure out how much time we have
	//	if(com_dedicated->integer)
	//		minUsec = SV_FrameUsec();
	/*	else
		{
			if(com_minimized->integer && com_maxfpsMinimized->integer > 0)
				minMsec = 1000 / com_maxfpsMinimized->integer;
			else if(com_unfocused->integer && com_maxfpsUnfocused->integer > 0)
				minMsec = 1000 / com_maxfpsUnfocused->integer;
			else if(com_maxfps->integer > 0)
				minMsec = 1000 / com_maxfps->integer;
			else
				minMsec = 1;

			timeVal = com_frameTime - lastTime;
			bias += timeVal - minMsec;

			if(bias > minMsec)
				bias = minMsec;

			// Adjust minMsec if previous frame took too long to render so
			// that framerate is stable at the requested value.
			minMsec -= bias;
		}*/
	//	timeVal = Com_TimeVal(minUsec);

	/*	do
		{
			if(timeVal < 1){
				NET_Sleep(0);
			}else{
				NET_Sleep((timeVal - 1));
			}
			timeVal = Com_TimeVal(minUsec);
		} while( timeVal );
	*/

	com_frameTime = Sys_MillisecondsLong();
	com_uFrameTime = Sys_MicrosecondsLong();

	usec = com_uFrameTime - lastTime;
	lastTime = com_uFrameTime;

	// mess with msec if needed
	usec = Com_ModifyUsec(usec);

	Cbuf_Execute();
	//
	// server side
	//

	Com_EventLoop();

#ifdef TIMEDEBUG
	if (com_speeds->integer)
	{
		timeBeforeServer = Sys_Milliseconds();
	}
#endif
	const unsigned long long eventsEnd = com_frameStats->boolean ? Sys_MicrosecondsLong() : 0;

	if (!SV_Frame(usec))
	{
		// The rest of this pass was sleep.
		if (eventsEnd)
			framePending += (unsigned int)(eventsEnd - com_uFrameTime);
		return;
	}

	PHandler_Event(PLUGINS_ONFRAME);

	Cbuf_Execute();
	NET_Sleep(0);
	NET_TcpServerPacketEventLoop();
	Sys_RunThreadCallbacks();
	Plugin_RunThreadCallbacks();
	Cbuf_Execute();

#ifdef TIMEDEBUG
	if (com_speeds->integer)
	{
		timeAfter = Sys_Milliseconds();
		timeBeforeEvents = timeAfter;
		timeBeforeClient = timeAfter;
	}
#endif

//	NET_FlushPacketQueue();
#ifdef TIMEDEBUG
	//
	// report timing information
	//
	if (com_speeds->integer)
	{
		int all, sv, ev, cl;

		all = timeAfter - timeBeforeServer;
		sv = timeBeforeEvents - timeBeforeServer;
		ev = timeBeforeServer - timeBeforeFirstEvents + timeBeforeClient - timeBeforeEvents;
		cl = timeAfter - timeBeforeClient;
		sv -= time_game;
		cl -= time_frontend + time_backend;

		Com_Printf(CON_CHANNEL_SYSTEM, "frame:%i all:%3i sv:%3i ev:%3i cl:%3i gm:%3i rf:%3i bk:%3i\n", com_frameNumber,
			all, sv, ev, cl, time_game, time_frontend, time_backend);
	}
#endif
	//
	// trace optimization tracking
	//
#ifdef TRACEDEBUG
	if (com_showtrace->integer)
	{
		extern int c_traces, c_brush_traces, c_patch_traces;
		extern int c_pointcontents;

		Com_Printf(CON_CHANNEL_SYSTEM, "%4i traces  (%ib %ip) %4i points\n", c_traces, c_brush_traces, c_patch_traces,
			c_pointcontents);
		c_traces = 0;
		c_brush_traces = 0;
		c_patch_traces = 0;
		c_pointcontents = 0;
	}
#endif
	com_frameNumber++;
	Com_WriteConfiguration();
	Com_UpdateRealtime();

	if (com_frameStats->boolean && com_sv_running->boolean)
		Com_FrameStatsEnd();

	/* Invokes Com_Error if needed */
	Sys_EnterCriticalSection(CRITSECT_COM_ERROR);
	if (Com_InError() == qtrue)
	{
		Com_Error(0, "Error Cleanup");
	}
	Sys_LeaveCriticalSection(CRITSECT_COM_ERROR);

	Sys_EnterCriticalSection(CRITSECT_WATCHDOG);
	watchdog_timer = 0;
	Sys_LeaveCriticalSection(CRITSECT_WATCHDOG);
}

char* Com_StringContains(char* str1, char* str2, int casesensitive)
{
	int len, i, j;

	len = strlen(str1) - strlen(str2);
	for (i = 0; i <= len; i++, str1++)
	{
		for (j = 0; str2[j]; j++)
		{
			if (casesensitive)
			{
				if (str1[j] != str2[j])
				{
					break;
				}
			}
			else
			{
				if (toupper(str1[j]) != toupper(str2[j]))
				{
					break;
				}
			}
		}
		if (!str2[j])
		{
			return str1;
		}
	}
	return NULL;
}

int Com_Filter(char* filter, char* name, int casesensitive)
{
	char buf[MAX_TOKEN_CHARS];
	char* ptr;
	int i, found;

	while (*filter)
	{
		if (*filter == '*')
		{
			filter++;
			for (i = 0; *filter; i++)
			{
				if (*filter == '*' || *filter == '?')
				{
					break;
				}
				buf[i] = *filter;
				filter++;
			}
			buf[i] = '\0';
			if (strlen(buf))
			{
				ptr = Com_StringContains(name, buf, casesensitive);
				if (!ptr)
				{
					return qfalse;
				}
				name = ptr + strlen(buf);
			}
		}
		else if (*filter == '?')
		{
			filter++;
			name++;
		}
		else if (*filter == '[' && *(filter + 1) == '[')
		{
			filter++;
		}
		else if (*filter == '[')
		{
			filter++;
			found = qfalse;
			while (*filter && !found)
			{
				if (*filter == ']' && *(filter + 1) != ']')
				{
					break;
				}
				if (*(filter + 1) == '-' && *(filter + 2) && (*(filter + 2) != ']' || *(filter + 3) == ']'))
				{
					if (casesensitive)
					{
						if (*name >= *filter && *name <= *(filter + 2))
						{
							found = qtrue;
						}
					}
					else
					{
						if (toupper(*name) >= toupper(*filter) && toupper(*name) <= toupper(*(filter + 2)))
						{
							found = qtrue;
						}
					}
					filter += 3;
				}
				else
				{
					if (casesensitive)
					{
						if (*filter == *name)
						{
							found = qtrue;
						}
					}
					else
					{
						if (toupper(*filter) == toupper(*name))
						{
							found = qtrue;
						}
					}
					filter++;
				}
			}
			if (!found)
			{
				return qfalse;
			}
			while (*filter)
			{
				if (*filter == ']' && *(filter + 1) != ']')
				{
					break;
				}
				filter++;
			}
			filter++;
			name++;
		}
		else
		{
			if (casesensitive)
			{
				if (*filter != *name)
				{
					return qfalse;
				}
			}
			else
			{
				if (toupper(*filter) != toupper(*name))
				{
					return qfalse;
				}
			}
			filter++;
			name++;
		}
	}
	return qtrue;
}

int Com_FilterPath(char* filter, char* name, int casesensitive)
{
	int i;
	char new_filter[MAX_QPATH];
	char new_name[MAX_QPATH];

	for (i = 0; i < MAX_QPATH - 1 && filter[i]; i++)
	{
		if (filter[i] == '\\' || filter[i] == ':')
		{
			new_filter[i] = '/';
		}
		else
		{
			new_filter[i] = filter[i];
		}
	}
	new_filter[i] = '\0';
	for (i = 0; i < MAX_QPATH - 1 && name[i]; i++)
	{
		if (name[i] == '\\' || name[i] == ':')
		{
			new_name[i] = '/';
		}
		else
		{
			new_name[i] = name[i];
		}
	}
	new_name[i] = '\0';
	return Com_Filter(new_filter, new_name, casesensitive);
}

qboolean Com_InError()
{
	return com_errorEntered;
}

/*
Com_Error

Both client and server can use this, and it will
do the appropriate thing.
*/
void QDECL Com_Error(int code, const char* fmt, ...)
{
	va_list argptr;
	static int lastErrorTime;
	static int errorCount;
	static int lastErrorCode;
	static qboolean mainThreadInError;
	int currentTime;
	jmp_buf* abortframe;
	mvabuf;
	char l_errorMessage[4096];

#ifndef NDEBUG
	Com_Printf(CON_CHANNEL_ERROR, "Com_Error entered:\n");
	Sys_PrintBacktrace(NULL);
#endif

	if (com_developer && com_developer->integer > 1)
		asm("int $3"); // SIGILL on windows - crash. Have to do something?

	Sys_EnterCriticalSection(CRITSECT_COM_ERROR);

	if (Sys_IsMainThread() == qfalse)
	{
		com_errorEntered = qtrue;

		va_start(argptr, fmt);
		Q_vsnprintf(l_errorMessage, sizeof(l_errorMessage), fmt, argptr);

		va_end(argptr);

		Q_strncpyz(com_errorMessage, l_errorMessage, sizeof(com_errorMessage));

		lastErrorCode = code;
		/* Terminate this thread and wait for the main-thread entering this function */
		if (Sys_IsDatabaseThread())
		{
			Sys_DatabaseCompleted();

			Sys_LeaveCriticalSection(CRITSECT_COM_ERROR);

			Com_Printf(CON_CHANNEL_ERROR, "%s\n", l_errorMessage);
			abortframe = (jmp_buf*)Sys_GetValue(2);
			longjmp(*abortframe, -1);
		}
		Sys_LeaveCriticalSection(CRITSECT_COM_ERROR);

		Com_Printf(CON_CHANNEL_ERROR, "%s\n", l_errorMessage);

		Sys_ExitThread(-1);
		return;
	}
	/* Main thread can't be twice in this function at same time */
	Sys_LeaveCriticalSection(CRITSECT_COM_ERROR);

	if (mainThreadInError == qtrue)
	{
		/* Com_Error() entered while shutting down. Now a fast shutdown! */
		Sys_Error("%s", com_errorMessage);
		return;
	}
	mainThreadInError = qtrue;

	if (com_errorEntered == qfalse)
	{
		com_errorEntered = qtrue;

		va_start(argptr, fmt);
		Q_vsnprintf(com_errorMessage, sizeof(com_errorMessage), fmt, argptr);
		va_end(argptr);
		lastErrorCode = code;
	}

	code = lastErrorCode;

	Cvar_RegisterInt("com_errorCode", code, code, code, CVAR_ROM, "The last calling error code");

	// if we are getting a solid stream of ERR_DROP, do an ERR_FATAL
	currentTime = Sys_Milliseconds();
	if (currentTime - lastErrorTime < 400)
	{
		if (++errorCount > 3)
		{
			code = ERR_FATAL;
		}
	}
	else
	{
		errorCount = 0;
	}

	lastErrorTime = currentTime;
	abortframe = (jmp_buf*)Sys_GetValue(2);

	if (code != ERR_DISCONNECT)
		Cvar_RegisterString("com_errorMessage", com_errorMessage, CVAR_ROM, "The last calling error message");

	if (code == ERR_DISCONNECT || code == ERR_SERVERDISCONNECT)
	{
		SV_Shutdown("Server disconnected");
		// make sure we can get at our local stuff
		/*FS_PureServerSetLoadedPaks("", "");*/
		com_errorEntered = qfalse;
		mainThreadInError = qfalse;
		longjmp(*abortframe, -1);
	}
	else if (code == ERR_DROP)
	{
		Com_Printf(CON_CHANNEL_SYSTEM, "********************\nERROR: %s\n********************\n", com_errorMessage);
		// exit() has hung here with every thread on a lock; the watchdog _exits so pm2 restarts us.
		Sys_BeginCrash();
		SV_Shutdown(va("Server crashed: %.900s", com_errorMessage));
		/*FS_PureServerSetLoadedPaks("", "");*/
		com_errorEntered = qfalse;
		mainThreadInError = qfalse;
		// longjmp (*abortframe, -1);
		exit(1);
	}
	else
	{
		Sys_BeginCrash();
		SV_SApiShutdown();
		SV_Shutdown(va("Server fatal crashed: %.900s", com_errorMessage));
		exit(1);
	}
	NET_Shutdown();
	Com_CloseLogFiles();
	Sys_Error("%s", com_errorMessage);
}

void Com_WriteConfigToFile(const char* filename)
{
	fileHandle_t f;

	f = FS_FOpenFileWrite(filename);
	if (!f)
	{
		Com_Printf(CON_CHANNEL_SYSTEM, "Couldn't write %s.\n", filename);
		return;
	}

	FS_Printf(f, "// generated by quake, do not modify\n");
	Cvar_WriteVariables(f);
	FS_FCloseFile(f);
}

/*
Com_WriteConfiguration

Writes key bindings and archived cvars to config file if modified
*/
void Com_WriteConfiguration(void)
{
	// if we are quiting without fully initializing, make sure
	// we don't write out anything
	if (!com_fullyInitialized)
	{
		return;
	}

	if (!(cvar_modifiedFlags & CVAR_ARCHIVE))
	{
		return;
	}
	cvar_modifiedFlags &= ~CVAR_ARCHIVE;

	Com_WriteConfigToFile(Q3CONFIG_CFG);
}

/*
Com_WriteConfig_f

Write the config file to a specific name
*/
void Com_WriteConfig_f(void)
{
	char filename[MAX_QPATH];

	if (Cmd_Argc() != 2)
	{
		Com_Printf(CON_CHANNEL_SYSTEM, "Usage: writeconfig <filename>\n");
		return;
	}

	Q_strncpyz(filename, Cmd_Argv(1), sizeof(filename));
	COM_DefaultExtension(filename, sizeof(filename), ".cfg");
	Com_Printf(CON_CHANNEL_SYSTEM, "Writing %s.\n", filename);
	Com_WriteConfigToFile(filename);
}

void Com_SyncThreads() { }

void Com_GetBspFilename(char* bspfilename, size_t len, const char* levelname)
{
	Com_sprintf(bspfilename, len, strstr(levelname, "mp_") ? "maps/mp/%s.d3dbsp" : "maps/%s.d3dbsp", levelname);
}

void __cdecl Com_ErrorAbort()
{
	Sys_Error("%s", &com_errorMessage);
}

void __cdecl Com_SetScriptSettings()
{
	int abort_on_error;
	int deven;

	deven = com_developer->integer || com_logfile->integer;
	abort_on_error = com_developer->integer;
	Scr_Settings(deven, com_developer_script->boolean, abort_on_error);
	//  Scr_Settings(deven, com_developer_script->current.enabled, abort_on_error, SCRIPTINSTANCE_CLIENT);
}

void __cdecl Com_Restart()
{
	//  XZoneInfo zoneInfo[1];

	//  com_codeTimeScale = 1.0;
	CL_ShutdownHunkUsers();
	SV_ShutdownGameProgs();
	Com_ShutdownDObj();
	DObjShutdown();
	XAnimShutdown();
	Com_ShutdownWorld();
	CM_Shutdown();
	SND_ShutdownChannels();
	Hunk_Clear();
	Hunk_ResetDebugMem();
	if (useFastFile->boolean)
	{
		DB_ReleaseXAssets();
	}
	Com_SetScriptSettings();
	com_fixedConsolePosition = 0;
	XAnimInit();
	DObjInit();
	Com_InitDObj();
}

void Com_Close()
{
	Com_ShutdownDObj();
	DObjShutdown();
	XAnimShutdown();
	Com_ShutdownWorld();
	CM_Shutdown();
	SND_ShutdownChannels();
	Hunk_Clear();
	if (useFastFile->boolean)
	{
		DB_ShutdownXAssets();
		DB_ShutdownXAssetPools();
	}
	Scr_Shutdown();
	Hunk_ShutdownDebugMemory();
}

int weaponInfoSource;

void __cdecl Com_SetWeaponInfoMemory(int source)
{
	weaponInfoSource = source;
}

void __cdecl Com_FreeWeaponInfoMemory(int source)
{
	if (source == weaponInfoSource)
	{
		weaponInfoSource = 0;
		BG_ShutdownWeaponDefFiles();
	}
}

const char* __cdecl Com_DisplayName(const char* name, const char* clanAbbrev, int type)
{
	const char* result;

	if (!*clanAbbrev)
	{
		type &= 0xFFFFFFFD;
	}
	switch (type)
	{
	case 3:
		result = va("[%s]%s", clanAbbrev, name);
		break;
	case 1:
		result = name;
		break;
	case 2:
		result = va("[%s]", clanAbbrev);
		break;
	default:
		result = "";
		break;
	}
	return result;
}

void* Debug_HitchWatchdog(void* arg)
{
	while (true)
	{
		Sys_EnterCriticalSection(CRITSECT_WATCHDOG);
		++watchdog_timer;
		if (watchdog_timer >= 40)
			asm("int $3");

		Sys_LeaveCriticalSection(CRITSECT_WATCHDOG);
		Sys_SleepMSec(100);
	}
	return NULL;
}

void Init_Watchdog()
{
	threadid_t tid;
	Sys_CreateNewThread(Debug_HitchWatchdog, &tid, NULL);
	Sys_SetThreadName(tid, "Watchdog");
}

// The file belongs to the CoD4X project: only its list of master servers is taken, nothing in it runs as a command.
static void Com_ApplyGlobalConfig(const char* text)
{
	char servers[1024];
	const char* line = strstr(text, "set sv_masterservers \"");

	if (line && sscanf(line, "set sv_masterservers \"%1023[^\"\r\n]", servers) == 1)
		Cvar_Set2("sv_masterservers", servers, qfalse);
}

qboolean Com_TryDownloadAndExecGlobalConfig()
{
	ftRequest_t* curfileobj;
	int transret;
	char content[8192];
	char globconfospath[1024];

	qboolean result = qfalse;
	curfileobj = HTTPRequest("https://raw.githubusercontent.com/callofduty4x/CoD4x_Server/master/globalconfig.cfg",
		"GET", NULL, "Accept: text/plain; charset=utf-8\r\n");

	if (curfileobj == NULL)
	{
		return result;
	}
	do
	{
		transret = FileDownloadSendReceive(curfileobj);
		Sys_SleepUSec(20000);
	} while (transret == 0);

	if (transret < 0)
	{
		FileDownloadFreeRequest(curfileobj);
		return result;
	}

	if (curfileobj->code != 200)
	{
		Com_Printf(CON_CHANNEL_SERVER, "Downloading of global config has failed with the following http code: %d\n",
			curfileobj->code);
		FileDownloadFreeRequest(curfileobj);
		return result;
	}

	if (sizeof(content) <= curfileobj->contentLength)
	{
		FileDownloadFreeRequest(curfileobj);
		return result;
	}

	Q_strncpyz(content, (const char*)curfileobj->recvmsg.data + curfileobj->headerLength,
		curfileobj->contentLength + 1);

	if (strstr(content, "CoD4X Global Config"))
	{
		FS_BuildOSPathForThread(fs_homepath->string, "globalconfig.cfg", "", globconfospath, 0);
		FS_StripTrailingSeperator(globconfospath);

		FS_WriteFileOSPath(globconfospath, content, strlen(content));
		Com_ApplyGlobalConfig(content);
		result = qtrue;
	}
	FileDownloadFreeRequest(curfileobj);
	return result;
}

void Com_DownloadAndExecGlobalConfig()
{
	char* buf;
	char globconfospath[1024];

	if (!Com_TryDownloadAndExecGlobalConfig())
	{
		FS_BuildOSPathForThread(fs_homepath->string, "globalconfig.cfg", "", globconfospath, 0);
		FS_StripTrailingSeperator(globconfospath);
		if (FS_ReadFileOSPath(globconfospath, (void**)&buf) >= 0)
		{
			Com_ApplyGlobalConfig(buf);
			FS_FreeFileOSPath(buf);
		}
	}
}
