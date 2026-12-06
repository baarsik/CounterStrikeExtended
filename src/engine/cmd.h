// cmd.h -- Command buffer and command execution
#pragma once

#include "common.h"
#include "engine_apiproxy.h"

#define MAX_CMD_ARGS 80

#define CMD_FLAG_PRIVILEGED 8
#define CMD_FLAG_FILTERED 16

typedef enum
{
	src_client, // came in over a net connection as a clc_stringcmd
				// host_client will be valid during this state.
	src_command // from the command buffer
} cmd_source_t;

//===========================================================================

/*

Command execution takes a null terminated string, breaks it into tokens,
then searches for a command or variable that matches the first token.

Commands can come from three sources, but the handler functions may choose
to dissallow the action or forward it to a remote server if the source is
not apropriate.

*/

#include "../common/command_types.h"

/*

Any number of commands can be added in a frame, from several different sources.
Most commands come from either keybindings or console line input, but remote
servers can also send across commands and entire text files can be execed.

The + command line options are also added to the command buffer.

The game starts with a Cbuf_AddText ("exec quake.rc\n"); Cbuf_Execute ();

*/
extern sizebuf_t cmd_text;
extern sizebuf_t cmd_text_untrusted;

void				Cbuf_Init();

void				Cbuf_AddText( const char* text );
// as new commands are generated from the console or keybindings,
// the text is added to the end of the command buffer.
void				Cbuf_AddFilteredText( char* text );
void				Cbuf_AddTextToUntrustedBuffer( const char* text );

void				Cbuf_InsertText( const char* text );
// when a command wants to issue other commands immediately, the text is
// inserted at the beginning of the buffer, before any remaining unexecuted
// commands.
void				Cbuf_InsertTextLines( char* text );
void				Cbuf_InsertTextToBuffer( const char* text, sizebuf_t* buffer, qboolean surroundNewlines );

void				Cbuf_Execute();
// Pulls off \n terminated lines of text from the command buffer and sends
// them through Cmd_ExecuteString.  Stops when the buffer is empty.
// Normally called once per frame, but may be explicitly invoked.
// Do not call inside a command function!
void				Cbuf_ExecuteFrame();
// The once-per-frame Cbuf_Execute. With fixed-rate movement, a wait in the
// trusted buffer holds it until the next movement command has been sent.
void				Cbuf_ExecuteCommandsFromBuffer( sizebuf_t* buffer, qboolean privileged, int commandLimit );

extern cmdalias_t* cmd_alias;
extern cmd_source_t cmd_source;
extern qboolean cmd_wait;

extern cmd_function_t* cmd_functions;
extern int cmd_argc;
extern char* cmd_argv[MAX_CMD_ARGS];
extern char* cmd_args;
extern const char* command_argv_empty;

void				Cmd_Init();
void				Cmd_Shutdown();

void				Cmd_AddCommand( char* name, xcommand_t function );
// called by the init functions of other parts of the program to
// register commands and functions to call for them.
// The cmd_name is referenced later, so it should not be in temp memory
// if function is NULL, the command will be forwarded to the server
// as a clc_stringcmd instead of executed locally
void				Cmd_AddCommandWithFlags( char* name, xcommand_t function, int flags );
void				Cmd_AddMallocCommand( char* name, xcommand_t function, int flags );
void				Cmd_AddHUDCommand( char* name, xcommand_t function );
void				Cmd_AddGameCommand( char* name, xcommand_t function );
void				Cmd_AddWrapperCommand( char* name, xcommand_t function );
void				Cmd_RemoveMallocedCmds( int flags );
void				Cmd_RemoveHudCmds();
void				Cmd_RemoveGameCmds();
void				Cmd_RemoveWrapperCmds();

qboolean			Cmd_Exists( const char* name );
// used by the cvar code to check for cvar / command name overlap
cmd_function_t*		Cmd_FindCmd( char* cmd_name );
cmd_function_t*		Cmd_FindCmdPrev( char* cmd_name );
cmd_function_t*		Cmd_GetFirstCmd();
char*				Cmd_CompleteCommand( char* search, int forward );
// attempts to match a partial command for automatic command line completion
// returns NULL if nothing fits

int					Cmd_Argc();
const char*			Cmd_Argv( int index );
const char*			Cmd_Args();
	// The functions that execute commands get their parameters with these
	// functions. Cmd_Argv () will return an empty string, not a NULL
	// if arg > argc, so string operations are allways safe.
int					Cmd_CheckParm( char* parm );
// Returns the position (1 to argc-1) in the command's argument list
// where the given parameter apears, or 0 if not present

void				Cmd_TokenizeString( const char* text );
// Takes a null terminated string.  Does not need to be /n terminated.
// breaks the string up into arg tokens.
void				Cmd_ExecuteString( const char* text, cmd_source_t source );
// Parses a single line of text into arguments and tries to execute it.
// The text can come from the command buffer, a remote client, or stdin.
void				Cmd_ExecuteStringWithPrivilegeCheck( const char* text, cmd_source_t source, qboolean privileged );
qboolean			Cmd_CurrentCommandIsPrivileged();

void				Cmd_ForwardToServer();
// adds the current command line as a clc_stringcmd to the client message.
// things like godmode, noclip, etc, are commands directed to the server,
// so when they are typed in at the console, they will need to be forwarded.
int					Cmd_ForwardToServerInternal( sizebuf_t* buffer );
int					Cmd_ForwardToServerUnreliable();

void				Cmd_StuffCmds_f();
void				Cmd_CmdList_f();
void				Cmd_Alias_f();
void				Cmd_Wait_f();
void				Cmd_Exec_f();
void				Cmd_Echo_f();

char*				CopyString( char* text );
