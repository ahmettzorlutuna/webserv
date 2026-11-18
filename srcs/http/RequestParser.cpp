#include "http/RequestParser.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include "utils/StringUtils.hpp"

const int STATUS_BAD_REQUEST = 400;
const int STATUS_NOT_IMPLEMENTED = 501;
const int STATUS_VERSION_NOT_SUPPORTED = 505;
const int STATUS_URI_TOO_LONG = 414;
const int STATUS_HEADER_TOO_LARGE = 431;
const int STATUS_PAYLOAD_TOO_LARGE = 413;

const size_t MAX_REQUEST_LINE_BYTES = 8192;
const size_t MAX_HEADER_BYTES = 32768;
const size_t MAX_CHUNK_LINE_BYTES = 1024;
const size_t MAX_LEADING_BLANK_LINES = 8;
const size_t MAX_HEADER_COUNT = 100;

namespace
{
    // Bytes 0x00-0x1f and 0x7f have no place in a request target: a NUL cuts the path
    // short for every C function that reads it later, and CR or LF can split a response.
    bool isControlCharacter(char c)
    {
        const unsigned char byte = static_cast<unsigned char>(c);

        return byte < 0x20 || byte == 0x7f;
    }

    // A tab is a legal part of a header value, so the caller can allow it.
    bool hasControlCharacter(const std::string& text, bool allowTab)
    {
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (allowTab && text[i] == '\t')
                continue;
            if (isControlCharacter(text[i]))
                return true;
        }
        return false;
    }

    // RFC 9110 "token" characters: letters, digits and !#$%&'*+-.^_`|~
    // Spaces, control characters and separators such as ":" "=" "(" are not allowed.
    bool isTokenCharacter(char c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return true;
        return c != '\0' && std::strchr("!#$%&'*+-.^_`|~", c) != NULL;
    }

    bool isValidHeaderName(const std::string& name)
    {
        if (name.empty())
            return false;
        for (size_t i = 0; i < name.size(); ++i)
        {
            if (!isTokenCharacter(name[i]))
                return false;
        }
        return true;
    }

    // The shape "HTTP/<digit>.<digit>"; says nothing about which versions we support.
    bool hasHttpVersionFormat(const std::string& version)
    {
        return version.size() == 8
            && version.compare(0, 5, "HTTP/") == 0
            && version[5] >= '0' && version[5] <= '9'
            && version[6] == '.'
            && version[7] >= '0' && version[7] <= '9';
    }
}

RequestParser::RequestParser()
    : _buffer(), _request(), _bodyLimit(0), _errorStatus(0), _state(REQUEST_LINE),
      _contentLength(0), _headerBytes(0), _headersComplete(false), _headersReported(false),
      _chunkRemaining(0), _blankLines(0), _headerCount(0)
{
}

RequestParser::~RequestParser()
{
}

void RequestParser::append(const char* data, size_t length)
{
    _buffer.append(data, length);
}

bool RequestParser::extractLine(std::string& line)
{
    const std::string::size_type newlinePos = _buffer.find('\n');
    if (newlinePos == std::string::npos)
        return false;

    // A lone "\n" is accepted too (like nginx), so "\r" is optional.
    std::string::size_type lineLength = newlinePos;
    if (lineLength > 0 && _buffer[lineLength - 1] == '\r')
        --lineLength;

    line = _buffer.substr(0, lineLength);
    _buffer.erase(0, newlinePos + 1);
    return true;
}

bool RequestParser::splitRequestLine(const std::string& line, std::string& method,
                                     std::string& target, std::string& version)
{
    const std::string::size_type firstSpace = line.find(' ');
    if (firstSpace == std::string::npos)
        return false;
    const std::string::size_type secondSpace = line.find(' ', firstSpace + 1);
    if (secondSpace == std::string::npos)
        return false;

    method = line.substr(0, firstSpace);
    target = line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    version = line.substr(secondSpace + 1);

    // An empty part means two spaces in a row; a space inside the version means a 4th part.
    return !method.empty() && !target.empty() && !version.empty()
        && version.find(' ') == std::string::npos;
}

int RequestParser::validateRequestLine(const std::string& method, const std::string& target,
                                       const std::string& version)
{
    // Method names are case-sensitive: "get" is malformed, "PATCH" is only unknown to us.
    for (size_t i = 0; i < method.size(); ++i)
    {
        if (method[i] < 'A' || method[i] > 'Z')
            return STATUS_BAD_REQUEST;
    }
    if (method != "GET" && method != "HEAD" && method != "POST" && method != "DELETE")
        return STATUS_NOT_IMPLEMENTED;

    if (target.empty() || target[0] != '/' || hasControlCharacter(target, false))
        return STATUS_BAD_REQUEST;

    if (!hasHttpVersionFormat(version))
        return STATUS_BAD_REQUEST;
    if (version != "HTTP/1.0" && version != "HTTP/1.1")
        return STATUS_VERSION_NOT_SUPPORTED;
    return 0;
}

void RequestParser::splitTarget(const std::string& target, std::string& path,
                                std::string& query)
{
    const std::string::size_type questionPos = target.find('?');
    if (questionPos == std::string::npos)
    {
        path = target;
        query.clear();
        return;
    }
    path = target.substr(0, questionPos);
    query = target.substr(questionPos + 1);
}

bool RequestParser::percentDecode(const std::string& encoded, std::string& decoded)
{
    decoded.clear();
    for (size_t i = 0; i < encoded.size(); ++i)
    {
        if (encoded[i] != '%')
        {
            decoded += encoded[i];
            continue;
        }
        // "%" must be followed by two more characters, both hex digits.
        if (i + 2 >= encoded.size())
            return false;
        const int high = StringUtils::hexDigitValue(encoded[i + 1]);
        const int low = StringUtils::hexDigitValue(encoded[i + 2]);
        if (high < 0 || low < 0)
            return false;
        const char decodedByte = static_cast<char>(high * 16 + low);
        if (isControlCharacter(decodedByte))
            return false;
        decoded += decodedByte;
        i += 2;
    }
    return true;
}

bool RequestParser::normalizePath(const std::string& path, std::string& result)
{
    const std::vector<std::string> parts = StringUtils::split(path, '/');
    std::vector<std::string> stack;

    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (parts[i] == ".")
            continue;
        if (parts[i] != "..")
        {
            stack.push_back(parts[i]);
            continue;
        }
        if (stack.empty())
            return false;
        stack.pop_back();
    }
    result.clear();
    for (size_t i = 0; i < stack.size(); ++i)
        result += "/" + stack[i];
    // The root and anything that names a directory ("/a/", "/a/.", "/a/..") end with a slash.
    const bool endsWithSlash = !path.empty() && path[path.size() - 1] == '/';
    const bool endsWithDots = !parts.empty() && (parts.back() == "." || parts.back() == "..");
    if (result.empty() || endsWithSlash || endsWithDots)
        result += "/";
    return true;
}

bool RequestParser::fail(int status)
{
    _errorStatus = status;
    _state = ERROR;
    return false;
}

bool RequestParser::applyRequestLine(const std::string& line)
{
    std::string method;
    std::string target;
    std::string version;
    std::string rawPath;
    std::string query;
    std::string decodedPath;
    std::string path;

    if (!splitRequestLine(line, method, target, version))
        return fail(STATUS_BAD_REQUEST);
    const int status = validateRequestLine(method, target, version);
    if (status != 0)
        return fail(status);
    // Split first, decode second: an encoded "%3F" must not start the query.
    splitTarget(target, rawPath, query);
    if (!percentDecode(rawPath, decodedPath) || !normalizePath(decodedPath, path))
        return fail(STATUS_BAD_REQUEST);
    _request.setMethod(method);
    _request.setUri(target);
    _request.setPath(path);
    _request.setQuery(query);
    _request.setVersion(version);
    return true;
}

bool RequestParser::splitHeaderLine(const std::string& line, std::string& name,
                                    std::string& value)
{
    if (line.empty() || line[0] == ' ' || line[0] == '\t')
        return false;
    // Split at the first ':' only; the value may contain more (a port, a date).
    const std::string::size_type colonPos = line.find(':');
    if (colonPos == std::string::npos)
        return false;

    name = line.substr(0, colonPos);
    value = StringUtils::trim(line.substr(colonPos + 1));
    return isValidHeaderName(name) && !hasControlCharacter(value, true);
}

// Adds one header to _request. A repeated header is joined with ", " ("Accept: a" and
// "Accept: b" become "a, b"), except Host and Content-Length, which may appear only once:
// two of them would make the target or the body length ambiguous (answers 400).
bool RequestParser::storeHeader(const std::string& name, const std::string& value)
{
    if (!_request.hasHeader(name))
    {
        _request.setHeader(name, value);
        return true;
    }
    const std::string lowerName = StringUtils::toLower(name);
    if (lowerName == "host" || lowerName == "content-length")
        return fail(STATUS_BAD_REQUEST);
    // setHeader() would replace the first value, so join the two ourselves.
    _request.setHeader(name, _request.getHeader(name) + ", " + value);
    return true;
}

bool RequestParser::validateHeaders()
{
    if (_request.getVersion() == "HTTP/1.1" && !_request.hasHeader("Host"))
        return fail(STATUS_BAD_REQUEST);

    const bool hasLength = _request.hasHeader("Content-Length");
    const bool hasEncoding = _request.hasHeader("Transfer-Encoding");

    // Two ways to say where the body ends: using both is ambiguous.
    if (hasLength && hasEncoding)
        return fail(STATUS_BAD_REQUEST);
    if (hasEncoding)
    {
        // HTTP/1.0 has no chunked coding: a 1.0 request that claims one is not trustworthy.
        if (_request.getVersion() == "HTTP/1.0")
            return fail(STATUS_BAD_REQUEST);
        if (StringUtils::toLower(_request.getHeader("Transfer-Encoding")) != "chunked")
            return fail(STATUS_NOT_IMPLEMENTED);
        _state = CHUNK_SIZE;
        return true;
    }
    if (hasLength)
    {
        if (!StringUtils::parseNumber(_request.getHeader("Content-Length"), _contentLength))
            return fail(STATUS_BAD_REQUEST);
        _state = (_contentLength == 0) ? COMPLETE : BODY;
        return true;
    }
    // Neither a length nor a coding: the request has no body (RFC 9112, section 6.3). A POST
    // like that is an empty one, and its location decides what it gets (a 405, an empty file,
    // the answer of a script), like with nginx.
    _state = COMPLETE;
    return true;
}

bool RequestParser::parseHeaders()
{
    std::string line;
    std::string name;
    std::string value;
    const size_t bufferedBefore = _buffer.size();

    if (!extractLine(line))
    {
        // Wait for the rest of the line, but not for an endless one.
        if (_headerBytes + _buffer.size() > MAX_HEADER_BYTES)
            return fail(STATUS_HEADER_TOO_LARGE);
        return false;
    }
    _headerBytes += bufferedBefore - _buffer.size();
    if (_headerBytes > MAX_HEADER_BYTES)
        return fail(STATUS_HEADER_TOO_LARGE);
    if (line.empty())
    {
        _headersComplete = validateHeaders();
        return false;
    }
    // Every header becomes a map entry: limit how many there can be.
    ++_headerCount;
    if (_headerCount > MAX_HEADER_COUNT)
        return fail(STATUS_HEADER_TOO_LARGE);
    if (!splitHeaderLine(line, name, value))
        return fail(STATUS_BAD_REQUEST);
    return storeHeader(name, value);
}

bool RequestParser::parseBody()
{
    // Decided from the header alone, before a single body byte is stored.
    if (_bodyLimit != 0 && _contentLength > _bodyLimit)
        return fail(STATUS_PAYLOAD_TOO_LARGE);

    const size_t missing = _contentLength - _request.getBody().size();
    const size_t available = std::min(missing, _buffer.size());

    // Only the missing bytes: whatever follows is the start of the next request.
    _request.appendBody(_buffer.data(), available);
    _buffer.erase(0, available);
    if (_request.getBody().size() < _contentLength)
        return false;
    _state = COMPLETE;
    return true;
}

bool RequestParser::parseChunkSize()
{
    std::string line;
    size_t size = 0;

    if (!extractLine(line))
    {
        // Same idea as the other lines: wait, but not for an endless one.
        if (_buffer.size() > MAX_CHUNK_LINE_BYTES + 1)
            return fail(STATUS_BAD_REQUEST);
        return false;
    }
    if (line.size() > MAX_CHUNK_LINE_BYTES)
        return fail(STATUS_BAD_REQUEST);
    // "5;name=value": everything from the ';' on is an extension we do not use.
    line = line.substr(0, line.find(';'));
    if (!StringUtils::parseHex(StringUtils::trim(line), size))
        return fail(STATUS_BAD_REQUEST);
    if (size == 0)
    {
        _state = TRAILERS;
        return true;
    }
    const size_t used = _request.getBody().size();
    if (_bodyLimit != 0 && (used > _bodyLimit || size > _bodyLimit - used))
        return fail(STATUS_PAYLOAD_TOO_LARGE);
    _chunkRemaining = size;
    _state = CHUNK_DATA;
    return true;
}

bool RequestParser::parseChunkData()
{
    const size_t available = std::min(_chunkRemaining, _buffer.size());

    _request.appendBody(_buffer.data(), available);
    _buffer.erase(0, available);
    _chunkRemaining -= available;
    if (_chunkRemaining > 0)
        return false;
    _state = CHUNK_DATA_END;
    return true;
}

bool RequestParser::parseChunkDataEnd()
{
    if (_buffer.size() < 2)
        return false;
    if (_buffer.compare(0, 2, "\r\n") != 0)
        return fail(STATUS_BAD_REQUEST);
    _buffer.erase(0, 2);
    _state = CHUNK_SIZE;
    return true;
}

bool RequestParser::parseTrailers()
{
    std::string line;
    const size_t bufferedBefore = _buffer.size();

    // Trailers are not used, but they must not grow without limit: they share the
    // budget of the header block.
    if (!extractLine(line))
    {
        if (_headerBytes + _buffer.size() > MAX_HEADER_BYTES)
            return fail(STATUS_HEADER_TOO_LARGE);
        return false;
    }
    _headerBytes += bufferedBefore - _buffer.size();
    if (_headerBytes > MAX_HEADER_BYTES)
        return fail(STATUS_HEADER_TOO_LARGE);
    if (line.empty())
        _state = COMPLETE;
    return true;
}

bool RequestParser::parseCurrentState()
{
    switch (_state)
    {
        case REQUEST_LINE:    return parseRequestLine();
        case HEADERS:         return parseHeaders();
        case BODY:            return parseBody();
        case CHUNK_SIZE:      return parseChunkSize();
        case CHUNK_DATA:      return parseChunkData();
        case CHUNK_DATA_END:  return parseChunkDataEnd();
        case TRAILERS:        return parseTrailers();
        default:              return false;     // COMPLETE and ERROR have nothing to read
    }
}

bool RequestParser::parseRequestLine()
{
    std::string line;

    if (!extractLine(line))
    {
        // No line end yet: wait for more bytes, but not for an endless line. One extra
        // byte is allowed because the "\r" of a maximum-size line may arrive before its "\n".
        if (_buffer.size() > MAX_REQUEST_LINE_BYTES + 1)
            return fail(STATUS_URI_TOO_LONG);
        return false;
    }
    if (line.size() > MAX_REQUEST_LINE_BYTES)
        return fail(STATUS_URI_TOO_LONG);
    // Blank lines before the request line are ignored (RFC 9112, section 2.2), but only a
    // few: endless ones would keep the parser busy without ever sending a request.
    if (line.empty())
    {
        ++_blankLines;
        if (_blankLines > MAX_LEADING_BLANK_LINES)
            return fail(STATUS_BAD_REQUEST);
        return true;
    }
    if (!applyRequestLine(line))
        return false;
    _state = HEADERS;
    return true;
}

RequestParser::Status RequestParser::parse()
{
    bool progressed = true;

    // One recv() may bring several lines: keep going while a step made progress.
    while (progressed && _state != ERROR)
    {
        progressed = parseCurrentState();
    }
    if (_state == ERROR)
        return FAILED;
    // The headers are complete: stop once, so that the caller can route the request and
    // call setBodyLimit() before any body byte is read.
    if (_headersComplete && !_headersReported)
    {
        _headersReported = true;
        return HEADERS_DONE;
    }
    if (_state == COMPLETE)
        return DONE;
    return NEED_MORE;
}

void RequestParser::setBodyLimit(size_t maxBytes)
{
    _bodyLimit = maxBytes;
}

int RequestParser::getErrorStatus() const
{
    return _errorStatus;
}

const HttpRequest& RequestParser::getRequest() const
{
    return _request;
}

void RequestParser::takeBody(std::string& body)
{
    std::string().swap(body);   // whatever `body` held is freed, not handed to the request
    _request.swapBody(body);
}

bool RequestParser::isIdle() const
{
    return _state == REQUEST_LINE && _buffer.empty();
}

void RequestParser::reset()
{
    // _buffer is kept: it may already hold the start of the next (pipelined) request.
    // The body is freed here: assigning an empty request would keep its memory for as long
    // as the connection stays open.
    std::string body;
    _request.swapBody(body);
    _request = HttpRequest();
    _bodyLimit = 0;
    _errorStatus = 0;
    _state = REQUEST_LINE;
    _contentLength = 0;
    _headerBytes = 0;
    _headersComplete = false;
    _headersReported = false;
    _chunkRemaining = 0;
    _blankLines = 0;
    _headerCount = 0;
}
