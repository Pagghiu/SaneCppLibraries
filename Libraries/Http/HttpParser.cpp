// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "HttpParser.h"
#include "../Common/Span.h"
#include "../Common/StringSpan.h"
#include <stdint.h>
#include <string.h> // memchr

namespace
{
static constexpr SC::StringSpan SC_HTTP_TRACKED_HEADERS[] = {"Content-Length", "Connection", "Content-Type",
                                                             "Transfer-Encoding"};
static_assert(sizeof(SC_HTTP_TRACKED_HEADERS) / sizeof(SC_HTTP_TRACKED_HEADERS[0]) ==
                  static_cast<SC::size_t>(SC::HttpParser::HeaderType::TransferEncoding) + 1,
              "Tracked header table must match HttpParser::HeaderType");

static char scHttpToLowerAscii(char value)
{
    return value >= 'A' and value <= 'Z' ? static_cast<char>(value + ('a' - 'A')) : value;
}

static bool scHttpEqualsIgnoreCaseAscii(const char* lhs, const char* rhs, SC::size_t length)
{
    for (SC::size_t idx = 0; idx < length; ++idx)
    {
        if (scHttpToLowerAscii(lhs[idx]) != scHttpToLowerAscii(rhs[idx]))
        {
            return false;
        }
    }
    return true;
}
} // namespace

// https://www.chiark.greenend.org.uk/~sgtatham/coroutines.html
#if SC_COMPILER_MSVC
#define SC_CAT(x, y)  SC_CAT2(x, y)
#define SC_CAT2(x, y) x##y
// https://developercommunity.visualstudio.com/t/-line-cannot-be-used-as-an-argument-for-constexpr/195665
//  __LINE__ cannot be used as a constexpr expression when edit and continue is enabled
#define SC_LINE int(SC_CAT(__LINE__, u))
#else
#define SC_LINE __LINE__
#endif

#define SC_CO_BEGIN(state)                                                                                             \
    switch (state)                                                                                                     \
    {                                                                                                                  \
    case 0:
#define SC_CO_RETURN(state, x)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
        state = SC_LINE;                                                                                               \
        return x;                                                                                                      \
    case SC_LINE:;                                                                                                     \
    } while (0)
#define SC_CO_FINISH(state)                                                                                            \
    state = -1;                                                                                                        \
    }
#define crReset(state) state = 0;

SC::Result SC::HttpParser::parse(Span<const char> data, size_t& readBytes, Span<const char>& parsedData)
{
    readBytes  = 0;
    parsedData = {};
    if (state == State::Finished)
    {
        return Result(true);
    }
    if (type == Type::Request)
    {
        if (token == Token::HeadersEnd)
        {
            if (state == State::Result)
            {
                state = State::Finished;
                return Result(true);
            }
        }
    }
    else
    {
        if (token == Token::Body)
        {
            if (state == State::Result)
            {
                state = State::Finished;
                return Result(true);
            }
        }
    }

    if (data.sizeInBytes() == 0)
    {
        return Result(true);
    }

    SC_CO_BEGIN(topLevelCoroutine);
    if (type == Type::Request)
    {
        //------------------------
        // Parse Method
        //------------------------
        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseMethod, Token::Method, HttpError::ParserMethodMalformed>(data, readBytes,
                                                                                                       parsedData)));
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);
        //------------------------
        // Parse URL
        //------------------------
        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        matchIndex   = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseUrl, Token::Url, HttpError::ParserRequestTargetMalformed>(data, readBytes,
                                                                                                        parsedData)));
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);
        //------------------------
        // Parse Version
        //------------------------
        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        matchIndex   = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseVersion<false>, Token::Version, HttpError::ParserVersionMalformed>(
                data, readBytes, parsedData)));
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);
    }
    else
    {
        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        matchIndex   = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseVersion<true>, Token::Version, HttpError::ParserVersionMalformed>(
                data, readBytes, parsedData)));
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);

        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        matchIndex   = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseStatusCode, Token::StatusCode, HttpError::ParserStatusCodeMalformed>(
                data, readBytes, parsedData)));
            statusCode = static_cast<uint32_t>(number);
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);
        //------------------------
        // Parse name
        //------------------------
        globalStart += globalLength;
        tokenStart   = globalStart;
        tokenLength  = 0;
        globalLength = 0;
        matchIndex   = 0;
        do
        {
            SC_TRY((process<&HttpParser::parseHeaderValue, Token::StatusString, HttpError::ParserStatusTextMalformed>(
                data, readBytes, parsedData)));
            SC_CO_RETURN(topLevelCoroutine, Result(true));
        } while (state == State::Parsing);
    }
    //------------------------
    // Parse Headers
    //------------------------
    while (true)
    {
        if (data.data()[0] == '\r')
        {
            //------------------------
            // Parse End of Headers
            //------------------------
            globalStart += globalLength;
            tokenStart   = globalStart;
            tokenLength  = 0;
            globalLength = 0;
            matchIndex   = 0;
            do
            {
                SC_TRY((process<&HttpParser::parseHeadersEnd, Token::HeadersEnd,
                                HttpError::ParserHeaderTerminatorMalformed>(data, readBytes, parsedData)));
                SC_CO_RETURN(topLevelCoroutine, Result(true));
            } while (state == State::Parsing);
            if (type == Type::Request)
            {
                break;
            }
            else
            {
                globalStart += globalLength;
                tokenStart   = globalStart;
                tokenLength  = 0;
                globalLength = 0;
                matchIndex   = 0;
                //------------------------
                // Parse Body
                //------------------------
                state = State::Parsing;
                token = Token::Body;
                do
                {
                    {
                        auto oldLength = tokenLength;
                        tokenLength += data.sizeInBytes();
                        if (tokenLength > contentLength)
                        {
                            tokenLength = static_cast<size_t>(contentLength);
                        }
                        readBytes = tokenLength - oldLength;
                    }
                    if (not data.sliceStartLength(0, readBytes, parsedData))
                        return Result::Error(HttpResultCategory, HttpError::ParserSpanInvalid);
                    if (tokenLength == contentLength)
                    {
                        state = State::Result;
                        break;
                    }
                    else
                    {
                        SC_CO_RETURN(topLevelCoroutine, Result(true));
                    }
                } while (true);
                break;
            }
        }
        else
        {
            //------------------------
            // Parse Header Name
            //------------------------
            globalStart += globalLength;
            tokenStart   = globalStart;
            tokenLength  = 0;
            globalLength = 0;
            matchIndex   = 0;
            do
            {
                SC_TRY((process<&HttpParser::parseHeaderName, Token::HeaderName, HttpError::ParserHeaderNameMalformed>(
                    data, readBytes, parsedData)));
                SC_CO_RETURN(topLevelCoroutine, Result(true));
            } while (state == State::Parsing);

            if (matchesHeader(HeaderType::TransferEncoding))
            {
                if (parsedTransferEncoding or parsedContentLength)
                    return Result::Error(HttpResultCategory, HttpError::BodyFramingHeadersConflict);
                parsedTransferEncoding = true;
            }
            if (matchesHeader(HeaderType::ContentLength))
            {
                if (parsedContentLength or parsedTransferEncoding)
                    return Result::Error(HttpResultCategory, HttpError::BodyFramingHeadersConflict);
                parsedContentLength = true;

                globalStart += globalLength;
                tokenStart   = globalStart;
                tokenLength  = 0;
                globalLength = 0;
                matchIndex   = 0;
                do
                {
                    SC_TRY((process<&HttpParser::parseNumberValue, Token::HeaderValue,
                                    HttpError::ParserContentLengthMalformed>(data, readBytes, parsedData)));
                    contentLength = number;
                    SC_CO_RETURN(topLevelCoroutine, Result(true));
                } while (state == State::Parsing);
            }
            else if (matchesHeader(HeaderType::Connection) and not parsedConnection)
            {
                parsedConnection = true;

                globalStart += globalLength;
                tokenStart   = globalStart;
                tokenLength  = 0;
                globalLength = 0;
                matchIndex   = 0;
                do
                {
                    SC_TRY((process<&HttpParser::parseConnectionValue, Token::HeaderValue,
                                    HttpError::ParserConnectionHeaderMalformed>(data, readBytes, parsedData)));
                    SC_CO_RETURN(topLevelCoroutine, Result(true));
                } while (state == State::Parsing);
            }
            else
            {
                //------------------------
                // Parse Header Value
                //------------------------
                globalStart += globalLength;
                tokenStart   = globalStart;
                tokenLength  = 0;
                globalLength = 0;
                matchIndex   = 0;
                do
                {
                    SC_TRY((process<&HttpParser::parseHeaderValue, Token::HeaderValue,
                                    HttpError::ParserHeaderValueMalformed>(data, readBytes, parsedData)));
                    SC_CO_RETURN(topLevelCoroutine, Result(true));
                } while (state == State::Parsing);
            }
        }
    }
    SC_CO_FINISH(topLevelCoroutine);
    return Result(true);
}

bool SC::HttpParser::matchesHeader(HeaderType headerName) const
{
    auto headerIndex = static_cast<size_t>(headerName);
    if (headerIndex >= numMatches)
        return false;
    return matchingHeaderValid[headerIndex];
}

template <bool (SC::HttpParser::*Func)(char), SC::HttpParser::Token currentResult, SC::HttpError malformed>
SC::Result SC::HttpParser::process(Span<const char>& data, size_t& readBytes, Span<const char>& parsedData)
{
    const auto initialStart  = tokenStart;
    const auto initialLength = tokenLength;
    const auto bytes         = data.data();

    token     = currentResult;
    state     = State::Parsing;
    readBytes = 0;

    bool fastPath = false;

    const size_t dataSize = data.sizeInBytes();
    if (nestedParserCoroutine == 0 and tokenLength == 0 and dataSize > 0)
    {
        if (Func == &HttpParser::parseHeaderName)
        {
            const auto found = ::memchr(bytes, ':', dataSize);
            if (found != nullptr)
            {
                const size_t headerLen = static_cast<size_t>(static_cast<const char*>(found) - bytes);
                for (size_t idx = 0; idx < numMatches; ++idx)
                {
                    matchingHeaderValid[idx] = false;
                    if (SC_HTTP_TRACKED_HEADERS[idx].sizeInBytes() == headerLen and
                        scHttpEqualsIgnoreCaseAscii(SC_HTTP_TRACKED_HEADERS[idx].bytesWithoutTerminator(), bytes,
                                                    headerLen))
                    {
                        matchingHeaderValid[idx] = true;
                    }
                }
                tokenLength = headerLen;
                readBytes   = headerLen + 1;
                state       = State::Result;
                fastPath    = true;
            }
        }
        else if (Func == &HttpParser::parseHeaderValue)
        {
            size_t startIndex = 0;
            while (startIndex < dataSize and bytes[startIndex] == ' ')
            {
                startIndex++;
            }
            const void* const found =
                startIndex < dataSize ? ::memchr(bytes + startIndex, '\r', dataSize - startIndex) : nullptr;
            if (found != nullptr)
            {
                const size_t crIndex = static_cast<size_t>(static_cast<const char*>(found) - bytes);
                if (crIndex + 1 < dataSize and bytes[crIndex + 1] == '\n')
                {
                    tokenStart += startIndex;
                    tokenLength = crIndex - startIndex;
                    readBytes   = crIndex + 2;
                    state       = State::Result;
                    fastPath    = true;
                }
            }
        }
    }
    if (not fastPath)
    {
        const char* it  = data.data();
        const char* end = it + data.sizeInBytes();
        while (it != end)
        {
            tokenLength++;
            if (not(this->*Func)(*it)) // can modify start or length with spaces
                return Result::Error(HttpResultCategory, malformed);
            readBytes++;
            if (state == State::Result)
            {
                break;
            }
            ++it;
        }
    }
    globalLength += readBytes;
    const auto startDelta  = tokenStart - initialStart;
    const auto lengthDelta = tokenLength - initialLength;
    if (state == State::Result)
    {
        if (not data.sliceStartLength(startDelta, lengthDelta, parsedData))
            return Result::Error(HttpResultCategory, HttpError::ParserSpanInvalid);
        if (not data.sliceStart(readBytes, data))
            return Result::Error(HttpResultCategory, HttpError::ParserSpanInvalid);
        crReset(nestedParserCoroutine);
    }
    else
    {
        if (not data.sliceStartLength(startDelta, lengthDelta, parsedData))
            return Result::Error(HttpResultCategory, HttpError::ParserSpanInvalid);
    }
    return Result(true);
}

bool SC::HttpParser::parseMethod(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    if (currentChar == 'G' or currentChar == 'g')
    {
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'E' or currentChar == 'e');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'T' or currentChar == 't');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == ' ');
        tokenLength--;
        method = Method::HttpGET;
    }
    else if (currentChar == 'H' or currentChar == 'h')
    {
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'E' or currentChar == 'e');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'A' or currentChar == 'a');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'D' or currentChar == 'd');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == ' ');
        tokenLength--;
        method = Method::HttpHEAD;
    }
    else if (currentChar == 'P' or currentChar == 'p')
    {
        SC_CO_RETURN(nestedParserCoroutine, true);
        if (currentChar == 'A' or currentChar == 'a')
        {
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'T' or currentChar == 't');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'C' or currentChar == 'c');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'H' or currentChar == 'h');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == ' ');
            tokenLength--;
            method = Method::HttpPATCH;
        }
        else if (currentChar == 'U' or currentChar == 'u')
        {
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'T' or currentChar == 't');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == ' ');
            tokenLength--;
            method = Method::HttpPUT;
        }
        else if (currentChar == 'O' or currentChar == 'o')
        {
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'S' or currentChar == 's');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == 'T' or currentChar == 't');
            SC_CO_RETURN(nestedParserCoroutine, true);
            SC_TRY(currentChar == ' ');
            tokenLength--;
            method = Method::HttpPOST;
        }
        else
        {
            return false;
        }
    }
    else if (currentChar == 'D' or currentChar == 'd')
    {
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'E' or currentChar == 'e');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'L' or currentChar == 'l');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'E' or currentChar == 'e');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'T' or currentChar == 't');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'E' or currentChar == 'e');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == ' ');
        tokenLength--;
        method = Method::HttpDELETE;
    }
    else if (currentChar == 'O' or currentChar == 'o')
    {
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'P' or currentChar == 'p');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'T' or currentChar == 't');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'I' or currentChar == 'i');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'O' or currentChar == 'o');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'N' or currentChar == 'n');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == 'S' or currentChar == 's');
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == ' ');
        tokenLength--;
        method = Method::HttpOPTIONS;
    }
    else
    {
        return false;
    }
    state = State::Result;
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseUrl(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    if (currentChar == '*')
    {
        state = State::Result;
    }
    else
    {
        while (currentChar != ' ')
            SC_CO_RETURN(nestedParserCoroutine, true);
        tokenLength--;
        state = State::Result;
    }
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

template <bool spaces>
bool SC::HttpParser::parseVersion(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    SC_TRY(currentChar == 'H' or currentChar == 'h');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == 'T' or currentChar == 't');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == 'T' or currentChar == 't');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == 'P' or currentChar == 'p');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == '/' or currentChar == '/');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == '1' or currentChar == '1');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == '.' or currentChar == '.');
    SC_CO_RETURN(nestedParserCoroutine, true);
    SC_TRY(currentChar == '1' or currentChar == '1');
    SC_CO_RETURN(nestedParserCoroutine, true);
    if (spaces)
    {
        SC_TRY(currentChar == ' ');
        tokenLength--;
    }
    else
    {
        SC_TRY(currentChar == '\r');
        tokenLength--;
        SC_CO_RETURN(nestedParserCoroutine, true);
        SC_TRY(currentChar == '\n');
        tokenLength--;
    }
    state = State::Result;
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseHeaderName(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    matchIndex = 0;
    for (size_t idx = 0; idx < numMatches; ++idx)
    {
        matchingHeader[idx]      = SC_HTTP_TRACKED_HEADERS[idx].sizeInBytes();
        matchingHeaderValid[idx] = false;
    }
    while (currentChar != ':')
    {
        for (size_t idx = 0; idx < numMatches; ++idx)
        {
            if (matchingHeader[idx] == 0)
            {
                matchingHeaderValid[idx] = false;
                continue;
            }
            if (scHttpToLowerAscii(SC_HTTP_TRACKED_HEADERS[idx].bytesIncludingTerminator()[matchIndex]) ==
                scHttpToLowerAscii(currentChar))
            {
                matchingHeader[idx] -= 1;
                if (matchingHeader[idx] == 0)
                {
                    matchingHeaderValid[idx] = true;
                }
            }
            else
            {
                matchingHeader[idx] = 0;
            }
        }
        matchIndex += 1;
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    state = State::Result;
    tokenLength--;
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseHeaderValue(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    while (currentChar == ' ')
    {
        tokenLength--;
        tokenStart++;
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    while (true)
    {
        if (currentChar == '\r')
        {
            tokenLength--;
            SC_CO_RETURN(nestedParserCoroutine, true);
            if (currentChar != '\n')
            {
                return false;
            }
            tokenLength--;
            state = State::Result;
            break;
        }
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseStatusCode(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    number = 0;
    while (currentChar == ' ')
    {
        tokenLength--;
        tokenStart++;
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    while (true)
    {
        if (currentChar >= '0' and currentChar <= '9')
        {
            if (matchIndex >= 20)
                return false; // too many digits
            number = number * 10 + static_cast<decltype(number)>(currentChar - '0');
            matchIndex++;
            SC_CO_RETURN(nestedParserCoroutine, true);
        }
        else if (currentChar == ' ')
        {
            tokenLength--;
            state = State::Result;
            break;
        }
        else
        {
            return false;
        }
    }
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseNumberValue(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    while (currentChar == ' ' or currentChar == '\t')
    {
        tokenLength--;
        tokenStart++;
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    number = 0;
    while (true)
    {
        if (currentChar >= '0' and currentChar <= '9')
        {
            if (number > (UINT64_MAX - static_cast<uint64_t>(currentChar - '0')) / 10)
                return false;
            number = number * 10 + static_cast<decltype(number)>(currentChar - '0');
            matchIndex++;
            SC_CO_RETURN(nestedParserCoroutine, true);
        }
        else if (matchIndex != 0 and currentChar == '\r')
        {
            tokenLength--;
            SC_CO_RETURN(nestedParserCoroutine, true);
            if (currentChar == '\n')
            {
                tokenLength--;
                state = State::Result;
                break;
            }
            else
            {
                return false;
            }
        }
        else
        {
            return false;
        }
    }
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseConnectionValue(char currentChar)
{
    // Matches "close" to set connectionKeepAlive = false
    // Any other value (like "keep-alive") keeps the default true
    static constexpr char closeStr[] = "close";

    SC_CO_BEGIN(nestedParserCoroutine);
    // Skip leading spaces
    while (currentChar == ' ')
    {
        tokenLength--;
        tokenStart++;
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    // Reset matchIndex to track matching "close"
    matchIndex = 0;
    while (true)
    {
        if (currentChar == '\r')
        {
            tokenLength--;
            SC_CO_RETURN(nestedParserCoroutine, true);
            if (currentChar != '\n')
            {
                return false;
            }
            tokenLength--;
            // Check if we matched "close" (5 characters)
            if (matchIndex == 5)
            {
                connectionKeepAlive = false;
            }
            state = State::Result;
            break;
        }
        // Track if current char matches "close"
        if (matchIndex < 5)
        {
            char c = currentChar;
            // Case insensitive comparison
            if (c >= 'A' and c <= 'Z')
            {
                c = static_cast<char>(c + ('a' - 'A'));
            }
            if (c == closeStr[matchIndex])
            {
                matchIndex++;
            }
            else
            {
                matchIndex = 6; // Mismatch, mark as not matching
            }
        }
        SC_CO_RETURN(nestedParserCoroutine, true);
    }
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}

bool SC::HttpParser::parseHeadersEnd(char currentChar)
{
    SC_CO_BEGIN(nestedParserCoroutine);
    if (currentChar != '\r')
    {
        return false;
    }
    tokenLength--;
    SC_CO_RETURN(nestedParserCoroutine, true);
    if (currentChar != '\n')
    {
        return false;
    }
    tokenLength--;
    state = State::Result;
    SC_CO_FINISH(nestedParserCoroutine);
    return true;
}
