//======== (C) Copyright 1999, 2000 Valve, L.L.C. All rights reserved. ========
//
// The copyright to the contents herein is the property of Valve, L.L.C.
// The contents may be used and/or copied only with the written permission of
// Valve, L.L.C., or in accordance with the terms and conditions stipulated in
// the agreement/contract under which the contents have been supplied.
//
// Purpose: 
//
// $Workfile:     $
// $NoKeywords: $
//=============================================================================

#include "icommandline.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>

#if defined(_WIN32)
#include <windows.h>
#else
#include <ctype.h>
#include <stdexcept>

#define _snprintf	snprintf
#endif

#define COMMAND_BUFFER_SIZE			4096
#define FORMATTED_INTEGER_LENGTH	64
#define PARAMETER_FILE_MARK			( (char)'@' )

#if defined(_WIN32)
#define PARAMETER_FILE_BUFFER_SIZE	MAX_PATH
#else
#define PARAMETER_FILE_BUFFER_SIZE	COMMAND_BUFFER_SIZE
#endif

static bool IsCommandWhitespace( char character )
{
#if defined(_WIN32)
	return isspace( (signed char)character ) != 0;
#else
    return std::isspace(static_cast<unsigned char>(character)) != 0;
#endif
}

// Token scanning reads every byte value, so unlike the retained Windows expansion path it
// never passes a negative char to isspace.
static bool IsTokenWhitespace( char character )
{
    return std::isspace(static_cast<unsigned char>(character)) != 0;
}

// Returns the end of the command-line token at token, past its closing quote when it is quoted.
static const char* CommandTokenEnd( const char* token )
{
    if (*token == '"') {
        ++token;
        while (*token && *token != '"') {
            ++token;
        }
        return *token ? token + 1 : token;
    }
    while (*token && !IsTokenWhitespace(*token)) {
        ++token;
    }
    return token;
}

static char* CommandTokenEnd( char* token )
{
    return const_cast<char*>(CommandTokenEnd(static_cast<const char*>(token)));
}

class CCommandLine : public ICommandLine
{
public:
	// Construction
	CCommandLine();
	virtual ~CCommandLine();

	void CreateCmdLine( const char* commandLine ) override;
#if !defined(_WIN32)
	void CreateCmdLine( int argc, const char** argv ) override;
#endif
	const char* GetCmdLine() override;
	const char* CheckParm( const char* parameter, char** value ) override;

	void RemoveParm( const char* parameter ) override;
	void AppendParm( const char* parameter, const char* values ) override;
	void SetParm( const char* parameter, const char* values ) override;
	void SetParm( const char* parameter, int value ) override;
#if defined(__APPLE__)
    bool RestoreCanonical(const char* commandLine);
#endif

private:
	char*	m_pszCmdLine;
};

static CCommandLine g_CmdLine;

ICommandLine* cmdline = &g_CmdLine;

#if defined(__APPLE__)
bool CCommandLine::RestoreCanonical(const char* commandLine) {
    if (!commandLine) {
        return false;
    }
    const std::size_t bytes = strnlen(commandLine, COMMAND_BUFFER_SIZE);
    if (bytes >= COMMAND_BUFFER_SIZE) {
        return false;
    }
    char* restored = new (std::nothrow) char[bytes + 1];
    if (!restored) {
        return false;
    }
    std::memcpy(restored, commandLine, bytes + 1);
    delete[] m_pszCmdLine;
    m_pszCmdLine = restored;
    return true;
}

bool RestoreMacLauncherCommandLine(const char* commandLine) {
    return g_CmdLine.RestoreCanonical(commandLine);
}
#endif

CCommandLine::CCommandLine()
	: m_pszCmdLine( NULL )
{
}

CCommandLine::~CCommandLine()
{
	delete[] m_pszCmdLine;
}

//-----------------------------------------------------------------------------
// Purpose: Return current command line
// Output : const char
//-----------------------------------------------------------------------------
const char* CCommandLine::GetCmdLine()
{
	return m_pszCmdLine;
}

#if !defined(_WIN32)
void CCommandLine::CreateCmdLine(int argc, const char** argv) {
    constexpr size_t PayloadLimit = COMMAND_BUFFER_SIZE - 1;
    constexpr size_t QuoteBytes = 2;
    constexpr size_t SeparatorBytes = 1;
    size_t encodedLength = 0;

    // Validate the legacy encoding before replacing the current command line.
    for (int index = 0; index < argc; ++index) {
        const char* argument = argv[index];
        const size_t argumentLength = strlen(argument);
        const bool quoted = strchr(argument, ' ') != nullptr;
        const size_t overhead = (index > 0 ? SeparatorBytes : 0) + (quoted ? QuoteBytes : 0);
        if (overhead > PayloadLimit - encodedLength ||
            argumentLength > PayloadLimit - encodedLength - overhead) {
            throw std::length_error("Command line exceeds 4095 bytes");
        }
        encodedLength += overhead + argumentLength;
    }

    char commandLine[COMMAND_BUFFER_SIZE];
    char* output = commandLine;
    for (int index = 0; index < argc; ++index) {
        const char* argument = argv[index];
        const size_t argumentLength = strlen(argument);
        const bool quoted = strchr(argument, ' ') != nullptr;
        if (index > 0) {
            *output++ = ' ';
        }
        if (quoted) {
            *output++ = '"';
        }
        memcpy(output, argument, argumentLength);
        output += argumentLength;
        if (quoted) {
            *output++ = '"';
        }
    }
    *output = '\0';
    CreateCmdLine(commandLine);
}
#endif

void CCommandLine::CreateCmdLine( const char* commandLine )
{
	char expanded[COMMAND_BUFFER_SIZE];
	char fileName[PARAMETER_FILE_BUFFER_SIZE];

	// Copy the input before releasing the current line, which may be the input itself.
	if ( commandLine == NULL )
	{
		commandLine = "";
	}
	char* copy = new char[strlen( commandLine ) + 1];
	strcpy( copy, commandLine );

	delete[] m_pszCmdLine;
	m_pszCmdLine = NULL;

	char* out = expanded;
	const char* cursor = copy;
	bool atTokenStart = true;

#pragma warning( suppress : 6011 )
	while ( *cursor != '\0' )
	{
		if ( (size_t)( out - expanded ) >= sizeof( expanded ) - 1 )
		{
			break;
		}

		if ( atTokenStart && *cursor == PARAMETER_FILE_MARK )
		{
			++cursor;

			const size_t fileNameLength = strcspn( cursor, "\0 " );
			if ( fileNameLength >= sizeof( fileName ) - 1 )
			{
				printf( "Parameter filename too long, skipping\n" );
				cursor += fileNameLength;
				if ( *cursor == '\0' )
				{
					break;
				}

				++cursor;
				continue;
			}

			memcpy( fileName, cursor, fileNameLength );
			fileName[fileNameLength] = '\0';

			if ( *cursor != '\0' )
			{
				++cursor;
			}

			// Now read in parameters from file
			FILE* parameterFile = fopen( fileName, "r" );
			if ( parameterFile != NULL )
			{
				// Keep fgetc's int result so a 0xFF byte is data, not EOF.
				int next = fgetc( parameterFile );
				while ( next != EOF )
				{
					if ( (size_t)( out - expanded ) >= sizeof( expanded ) - 2 )
					{
						break;
					}

					if ( next == '\n' )
					{
						next = ' ';
					}

					*out++ = (char)next;
					next = fgetc( parameterFile );
				}

				// Add a terminating space character
				*out++ = ' ';
				fclose( parameterFile );
			}
			else
			{
				printf( "Parameter file '%s' not found, skipping...", fileName );
			}

			continue;
		}

		atTokenStart = IsCommandWhitespace( *cursor );
		*out++ = *cursor++;
	}

	*out = '\0';
	delete[] copy;

	m_pszCmdLine = new char[strlen( expanded ) + 1];
	strcpy( m_pszCmdLine, expanded );
}

const char* CCommandLine::CheckParm( const char* parameter, char** value )
{
    // Match complete tokens and keep whole, unquoted values; the value buffer holds the whole command line.
    static char parameterValue[COMMAND_BUFFER_SIZE];

    if (value) {
        *value = NULL;
    }
    if (m_pszCmdLine == NULL || parameter == NULL) {
        return NULL;
    }

    const std::size_t parameterLength = std::strlen(parameter);
    const char* cursor = m_pszCmdLine;
    while (*cursor) {
        while (IsTokenWhitespace(*cursor)) {
            ++cursor;
        }
        // Callers read the parameter's text at the returned token, so only an unquoted token matches.
        const char* token = cursor;
        cursor = CommandTokenEnd(token);
        if (static_cast<std::size_t>(cursor - token) != parameterLength ||
            std::strncmp(token, parameter, parameterLength) != 0) {
            continue;
        }
        if (value == NULL) {
            return token;
        }
        while (IsTokenWhitespace(*cursor)) {
            ++cursor;
        }
        if (!*cursor) {
            return token;
        }
        const char* valueEnd = CommandTokenEnd(cursor);
        const bool valueQuoted = *cursor == '"';
        const char* valueBegin = valueQuoted ? cursor + 1 : cursor;
        if (valueQuoted && valueEnd > valueBegin && valueEnd[-1] == '"') {
            --valueEnd;
        }
        const std::size_t valueLength = static_cast<std::size_t>(valueEnd - valueBegin);
        if (valueLength >= sizeof(parameterValue)) {
            return token;
        }
        std::memcpy(parameterValue, valueBegin, valueLength);
        parameterValue[valueLength] = '\0';
        *value = parameterValue;
        return token;
    }
    return NULL;
}

void CCommandLine::RemoveParm( const char* parameter )
{
	if ( m_pszCmdLine == NULL || parameter == NULL || *parameter == '\0' )
	{
		return;
	}

    // Edit exact token spans in the already-expanded line. Rebuilding it
    // from native argv would lose its existing quoting and response-file text.
    const std::size_t parameterLength = std::strlen(parameter);
    char* cursor = m_pszCmdLine;
    while (*cursor) {
        while (IsTokenWhitespace(*cursor)) {
            ++cursor;
        }
        char* end = CommandTokenEnd(cursor);
        if (static_cast<std::size_t>(end - cursor) != parameterLength ||
            std::strncmp(cursor, parameter, parameterLength) != 0) {
            cursor = end;
            continue;
        }
        while (*end) {
            while (IsTokenWhitespace(*end)) {
                ++end;
            }
            if (!*end || *end == '-' || *end == '+') {
                break;
            }
            end = CommandTokenEnd(end);
        }
        std::memmove(cursor, end, std::strlen(end) + 1);
    }

	for ( ;; )
	{
		const size_t end = strlen( m_pszCmdLine );
		if ( end == 0 || m_pszCmdLine[end - 1] != ' ' )
		{
			break;
		}

		m_pszCmdLine[end - 1] = '\0';
	}
}

//-----------------------------------------------------------------------------
// Purpose: Append parameter and argument values to command line
// Input  : *pszParm - 
//			*pszValues - 
//-----------------------------------------------------------------------------
void CCommandLine::AppendParm( const char* parameter, const char* values )
{
	size_t newLength = strlen( parameter );
	if ( values != NULL )
	{
		newLength += strlen( values ) + 1; // Values + leading space character.
	}
	++newLength;

	if ( m_pszCmdLine == NULL )
	{
		m_pszCmdLine = new char[newLength];
		strcpy( m_pszCmdLine, parameter );
		if ( values != NULL )
		{
			strcat( m_pszCmdLine, " " );
			strcat( m_pszCmdLine, values );
		}

		return;
	}

	// Remove any remnants from the current Cmd Line.
	RemoveParm( parameter );

	newLength += strlen( m_pszCmdLine ) + 1 + 1;

	char* updated = new char[newLength];
	memset( updated, 0, newLength );

	strcpy( updated, m_pszCmdLine ); // Copy old command line.
	strcat( updated, " " ); // Put in a space
	strcat( updated, parameter );
	if ( values != NULL )
	{
		strcat( updated, " " );
		strcat( updated, values );
	}

	delete[] m_pszCmdLine;
	m_pszCmdLine = updated;
}

void CCommandLine::SetParm( const char* parameter, const char* values )
{
	RemoveParm( parameter );
	AppendParm( parameter, values );
}

void CCommandLine::SetParm( const char* parameter, int value )
{
	char text[FORMATTED_INTEGER_LENGTH];

	_snprintf( text, sizeof( text ), "%d", value );
	SetParm( parameter, text );
}
