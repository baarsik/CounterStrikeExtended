//=============================================================================
//
// Purpose: checks for text that GameUI pastes into console commands
//
//=============================================================================

#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

// Cbuf ends a command at ';' outside quotes and at a line break anywhere; a quote cannot be
// escaped, so it ends a quoted argument. Carriage returns are refused as line breaks too.
static constexpr char UNQUOTED_ARGUMENT_BREAKS[] = ";\"\n\r";
static constexpr char QUOTED_ARGUMENT_BREAKS[] = "\"\n\r";

// Returns whether text can follow a console command unquoted without adding commands,
// i.e. it has no command separator, quote or line break
inline bool UTIL_IsUnquotedCommandArgument( const char* text )
{
    return text && !strpbrk( text, UNQUOTED_ARGUMENT_BREAKS );
}

// Returns whether text can go inside a quoted console command argument without closing
// the quote or ending the command, i.e. it has no quote or line break
inline bool UTIL_IsQuotedCommandArgument( const char* text )
{
    return text && !strpbrk( text, QUOTED_ARGUMENT_BREAKS );
}

// Removes the quotes and line breaks so that text can go inside a quoted argument
inline void UTIL_StripQuotedCommandBreaks( char* text )
{
    char* destination = text;
    for ( const char* source = text; *source; source++ )
    {
        if ( !strchr( QUOTED_ARGUMENT_BREAKS, *source ) )
        {
            *destination++ = *source;
        }
    }
    *destination = '\0';
}

// Copies source into buffer; returns false and leaves buffer unchanged when it does not fit
inline bool UTIL_CopyString( char* buffer, size_t bufferSize, const char* source )
{
    if ( !source )
    {
        return false;
    }

    const size_t length = strlen( source );
    if ( length >= bufferSize )
    {
        return false;
    }

    memcpy( buffer, source, length + 1 );
    return true;
}

// Copies the longest prefix of source that fits into buffer without splitting a UTF-8 character;
// returns the number of bytes copied before the terminator
inline size_t UTIL_CopyUtf8Prefix( char* buffer, size_t bufferSize, const char* source )
{
    constexpr unsigned char UTF8_CONTINUATION_MASK = 0xC0;
    constexpr unsigned char UTF8_CONTINUATION_BYTE = 0x80;

    if ( !bufferSize )
    {
        return 0;
    }

    size_t length = source ? strlen( source ) : 0;
    if ( length >= bufferSize )
    {
        length = bufferSize - 1;
        // Back up to the lead byte of a character that would be cut
        while ( length && ( static_cast<unsigned char>( source[length] ) & UTF8_CONTINUATION_MASK ) ==
            UTF8_CONTINUATION_BYTE )
        {
            --length;
        }
    }

    if ( length )
    {
        memmove( buffer, source, length );
    }
    buffer[length] = '\0';
    return length;
}

// Formats into buffer; returns false and leaves buffer empty when the result does not fit,
// so that a cut command is never run. Also correct where vsnprintf is mapped to _vsnprintf.
inline bool UTIL_FormatString( char* buffer, size_t bufferSize, const char* format, ... )
{
    if ( !bufferSize )
    {
        return false;
    }

    va_list arguments;
    va_start( arguments, format );
    const int length = vsnprintf( buffer, bufferSize, format, arguments );
    va_end( arguments );
    if ( length < 0 || static_cast<size_t>( length ) >= bufferSize )
    {
        buffer[0] = '\0';
        return false;
    }

    return true;
}
