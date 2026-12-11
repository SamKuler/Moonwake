#include "WebDavClient.h"

#include "platform/StrictUtf8.h"

#if JUCE_MAC
 #include <libxml/parser.h>

 #include <charconv>
 #include <chrono>
 #include <iomanip>
 #include <sstream>
 #include <unordered_set>
#endif

namespace
{
bool isUnreserved (unsigned char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
        || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == '_' || ch == '~';
}

std::optional<juce::String> normaliseSegment (const juce::String& segment)
{
    const auto bytes = segment.toStdString();
    std::string encoded, decoded;
    constexpr char hex[] = "0123456789ABCDEF";
    for (size_t index = 0; index < bytes.size(); ++index)
    {
        auto ch = static_cast<unsigned char> (bytes[index]);
        const auto escaped = ch == '%';
        if (escaped)
        {
            if (index + 2 >= bytes.size()) return std::nullopt;
            const auto first = juce::CharacterFunctions::getHexDigitValue (static_cast<unsigned char> (bytes[index + 1]));
            const auto second = juce::CharacterFunctions::getHexDigitValue (static_cast<unsigned char> (bytes[index + 2]));
            if (first < 0 || second < 0) return std::nullopt;
            ch = static_cast<unsigned char> (first * 16 + second);
            index += 2;
        }
        if (ch < 32 || ch == 127 || ch == '\\') return std::nullopt;
        decoded += static_cast<char> (ch);
        constexpr std::string_view reserved = "!$&'()*+,;=:@";
        if (isUnreserved (ch) || (! escaped && reserved.find (static_cast<char> (ch)) != std::string_view::npos))
            encoded += static_cast<char> (ch);
        else
        {
            encoded += '%';
            encoded += hex[ch / 16];
            encoded += hex[ch % 16];
        }
    }

    const auto size = static_cast<int> (decoded.size());
    if (! moonwake::isStrictUtf8 (decoded)) return std::nullopt;

    // Keep escaped slashes within the segment, including on servers that decode them.
    const auto components = juce::StringArray::fromTokens (
        juce::String::fromUTF8 (decoded.data(), size), "/", {});
    if (components.contains (".") || components.contains ("..")) return std::nullopt;
    return juce::String (encoded);
}

void joinPath (juce::String& path, const juce::String& child)
{
    if (child.isNotEmpty())
    {
        if (path.isNotEmpty()) path += "/";
        path += child;
    }
}

juce::String stripLeadingSlash (const juce::String& path)
{
    return path.startsWithChar ('/') ? path.substring (1) : path;
}

juce::String absolutePath (const juce::String& url)
{
    const auto slash = url.indexOfChar (url.indexOf ("://") + 3, '/');
    return slash < 0 ? juce::String() : url.substring (slash + 1);
}

WebDavListing failure (juce::String error)
{
    return { {}, std::move (error) };
}

#if JUCE_MAC
bool davTag (const xmlNode* node, const char* name)
{
    return node->type == XML_ELEMENT_NODE && node->ns != nullptr
        && xmlStrEqual (node->ns->href, BAD_CAST "DAV:") && xmlStrEqual (node->name, BAD_CAST name);
}

const xmlNode* childNamed (const xmlNode* parent, const char* name)
{
    for (auto* child = parent->children; child != nullptr; child = child->next)
        if (davTag (child, name))
            return child;
    return nullptr;
}

juce::String text (const xmlNode* node)
{
    if (node == nullptr) return {};
    auto* bytes = xmlNodeGetContent (node);
    const auto value = juce::String::fromUTF8 (reinterpret_cast<const char*> (bytes));
    xmlFree (bytes);
    return value.trim();
}

int statusCode (const xmlNode* parent)
{
    const auto status = text (childNamed (parent, "status"));
    if (! status.startsWith ("HTTP/")) return 0;
    const auto code = status.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false);
    return code.length() == 3 && code.containsOnly ("0123456789") ? code.getIntValue() : 0;
}

juce::int64 byteCount (const juce::String& value)
{
    const auto encoded = value.toStdString();
    juce::int64 size = 0;
    const auto result = std::from_chars (encoded.data(), encoded.data() + encoded.size(), size);
    return result.ec == std::errc() && result.ptr == encoded.data() + encoded.size() && size >= 0 ? size : 0;
}

juce::int64 modificationTime (const juce::String& value)
{
    std::istringstream stream (value.toStdString());
    stream.imbue (std::locale::classic());
    std::tm time {};
    if (! (stream >> std::get_time (&time, "%a, %d %b %Y %H:%M:%S GMT"))) return 0;
    using namespace std::chrono;
    const auto date = year (time.tm_year + 1900) / (time.tm_mon + 1) / time.tm_mday;
    if (! date.ok()) return 0;
    return duration_cast<milliseconds> (sys_days (date).time_since_epoch() + hours (time.tm_hour)
                                        + minutes (time.tm_min) + seconds (time.tm_sec)).count();
}

std::optional<juce::String> responsePath (const juce::String& href, const juce::URL& requestedUrl)
{
    if (href.isEmpty() || href.containsAnyOf ("?#")) return std::nullopt;
    if (href.startsWithChar ('/'))
        return WebDavClient::normaliseRelativePath (href.substring (1));
    const auto absolute = juce::URL::createWithoutParsing (href);
    if (! SourceHttp::sameOrigin (absolute, requestedUrl)) return std::nullopt;
    return WebDavClient::normaliseRelativePath (absolutePath (href));
}

WebDavListing parseListing (const juce::MemoryBlock& body, const juce::URL& url,
                            const juce::String& requestedDirectory, const std::atomic_bool* cancelled)
{
    const std::unique_ptr<xmlDoc, decltype (&xmlFreeDoc)> document (xmlReadMemory (
        static_cast<const char*> (body.getData()), static_cast<int> (body.getSize()), nullptr, nullptr,
        XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING), xmlFreeDoc);
    const auto* root = document != nullptr ? xmlDocGetRootElement (document.get()) : nullptr;
    if (root == nullptr || document->intSubset != nullptr || document->extSubset != nullptr
        || ! davTag (root, "multistatus"))
        return failure ("WebDAV returned an invalid multistatus document.");

    const auto requestedPath = absolutePath (url.toString (true));
    const auto prefix = requestedPath.isEmpty() ? juce::String() : requestedPath + "/";
    WebDavListing listing;
    std::unordered_set<std::string> names;
    for (auto* node = root->children; node != nullptr; node = node->next)
    {
        if (cancelled != nullptr && cancelled->load()) return failure ("WebDAV listing was cancelled.");
        if (! davTag (node, "response")) continue;
        const auto path = responsePath (text (childNamed (node, "href")), url);
        if (! path || (*path != requestedPath && (! path->startsWith (prefix)
                || path->substring (prefix.length()).containsChar ('/'))))
            return failure ("WebDAV returned a path outside the requested directory.");

        const auto responseStatus = statusCode (node);
        if (responseStatus != 0 && (responseStatus < 200 || responseStatus >= 300))
            return failure ("WebDAV could not list an entry (HTTP " + juce::String (responseStatus) + ").");

        WebDavEntry entry;
        bool hasProperties = false;
        int propertyStatus = 0;
        for (auto* propstat = node->children; propstat != nullptr; propstat = propstat->next)
        {
            if (! davTag (propstat, "propstat")) continue;
            const auto status = statusCode (propstat);
            if (status < 200 || status >= 300)
            {
                propertyStatus = status;
                continue;
            }
            const auto* prop = childNamed (propstat, "prop");
            if (prop == nullptr) continue;
            hasProperties = true;
            if (const auto* kind = childNamed (prop, "resourcetype"))
                entry.directory = childNamed (kind, "collection") != nullptr;
            if (const auto* size = childNamed (prop, "getcontentlength"))
                entry.sizeBytes = byteCount (text (size));
            if (const auto* etag = childNamed (prop, "getetag"))
                entry.etag = text (etag);
            if (const auto* modified = childNamed (prop, "getlastmodified"))
                entry.modifiedAtMs = WebDavClient::lastModified (text (modified));
        }
        if (! hasProperties)
            return failure (propertyStatus != 0
                ? "WebDAV could not read entry properties (HTTP " + juce::String (propertyStatus) + ")."
                : "WebDAV returned an entry without properties.");
        if (*path == requestedPath) continue;

        const auto leaf = path->substring (prefix.length());
        if (! names.insert (leaf.toStdString()).second) continue;
        entry.path = requestedDirectory;
        joinPath (entry.path, leaf);
        entry.displayName = juce::URL::removeEscapeChars (leaf.replace ("+", "%2B"));
        listing.entries.push_back (std::move (entry));
    }
    return listing;
}
#endif
}

std::optional<juce::String> WebDavClient::normaliseRelativePath (const juce::String& path)
{
    const auto withoutTrailingSlash = path.endsWithChar ('/') ? path.dropLastCharacters (1) : path;
    if (path.startsWithChar ('/')) return std::nullopt;
    if (withoutTrailingSlash.isEmpty()) return juce::String {};

    juce::String result;
    for (const auto& component : juce::StringArray::fromTokens (withoutTrailingSlash, "/", {}))
    {
        const auto segment = normaliseSegment (component);
        if (! segment || segment->isEmpty()) return std::nullopt;
        joinPath (result, *segment);
    }
    return result;
}

juce::int64 WebDavClient::lastModified (const juce::String& httpDate)
{
#if JUCE_MAC
    return modificationTime (httpDate);
#else
    juce::ignoreUnused (httpDate);
    return 0;
#endif
}

juce::URL WebDavClient::resourceUrl (const WebDavConnection& connection, const juce::String& encodedRelativePath)
{
    const auto base = juce::URL::createWithoutParsing (connection.baseUrl);
    if (! SourceHttp::isHttpUrl (base, false)) return {};
    const auto basePath = normaliseRelativePath (absolutePath (connection.baseUrl));
    const auto root = normaliseRelativePath (stripLeadingSlash (connection.rootPath));
    const auto relative = normaliseRelativePath (encodedRelativePath);
    if (! basePath || ! root || ! relative) return {};

    auto path = *basePath;
    joinPath (path, *root);
    joinPath (path, *relative);
    const auto slash = connection.baseUrl.indexOfChar (connection.baseUrl.indexOf ("://") + 3, '/');
    const auto authority = slash < 0 ? connection.baseUrl : connection.baseUrl.substring (0, slash);
    return juce::URL::createWithoutParsing (authority + "/" + path);
}

juce::Result WebDavClient::addAuthorization (const WebDavConnection& connection,
                                            const SourceCredentials& credentials, juce::StringPairArray& headers)
{
    if (connection.username.isEmpty()) return juce::Result::ok();
    if (connection.username.containsChar (':'))
        return juce::Result::fail ("WebDAV username cannot contain a colon.");
    juce::String password;
    const auto credential = credentials.read (connection.credentialId, password);
    if (credential.failed()) return credential;
    const auto combined = connection.username + ":" + password;
    headers.set ("Authorization", "Basic " + juce::Base64::toBase64 (combined.toRawUTF8(), combined.getNumBytesAsUTF8()));
    return juce::Result::ok();
}

WebDavListing WebDavClient::list (const WebDavConnection& connection, const juce::String& directory,
                                 const SourceCredentials& credentials, const std::atomic_bool* cancelled,
                                 const std::optional<juce::String>& draftPassword)
{
    if (cancelled != nullptr && cancelled->load()) return failure ("WebDAV listing was cancelled.");
    const auto relative = normaliseRelativePath (directory);
    const auto url = resourceUrl (connection, directory);
    if (! relative || url.isEmpty()) return failure ("Invalid WebDAV server or directory path.");

    SourceHttpRequest request;
    const auto textUrl = url.toString (true);
    request.url = textUrl.endsWithChar ('/') ? url : juce::URL::createWithoutParsing (textUrl + "/");
    request.method = "PROPFIND";
    request.headers.set ("Depth", "1");
    request.headers.set ("Content-Type", "application/xml; charset=utf-8");
    constexpr std::string_view query =
        "<propfind xmlns=\"DAV:\"><prop><resourcetype/><getcontentlength/>"
        "<getetag/><getlastmodified/></prop></propfind>";
    request.body.append (query.data(), query.size());
    if (draftPassword && connection.username.isNotEmpty())
    {
        if (connection.username.containsChar (':')) return failure ("Invalid WebDAV username.");
        const auto combined = connection.username + ":" + *draftPassword;
        request.headers.set ("Authorization", "Basic " + juce::Base64::toBase64 (combined.toRawUTF8(), combined.getNumBytesAsUTF8()));
    }
    else if (const auto authorization = addAuthorization (connection, credentials, request.headers); authorization.failed())
        return failure (authorization.getErrorMessage());
    const auto response = SourceHttp::request (request, cancelled);
    if (response.error.isNotEmpty()) return failure (response.error);
    if (response.status != 207)
        return failure ("WebDAV directory request returned HTTP " + juce::String (response.status) + ".");
#if JUCE_MAC
    return parseListing (response.bytes, url, *relative, cancelled);
#else
    return failure ("WebDAV is unavailable on this platform.");
#endif
}
