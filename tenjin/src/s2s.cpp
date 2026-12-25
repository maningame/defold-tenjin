// S2S purchase queue (s2s.h). Tenjin keeps every accepted request as a separate row, so the whole file is about
// never sending a purchase twice by accident while still not losing it: SPEC.md, "S2S queue".
#include "s2s.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace dmTenjin
{

enum Postponed
{
    POSTPONED_NONE = 0,
    POSTPONED_NOT_INITIALIZED = 1,
    POSTPONED_NO_INSTALLATION_ID = 2,
    POSTPONED_NO_CONSENT = 3,
};

static const char* POSTPONED_NAMES[] = {"", "not_initialized", "no_installation_id", "no_consent"};
static const char* FILE_HEADER = "tenjin-s2s 1";
static const int64_t MAX_TIME = 1000000000000ll; // seconds; keeps the arithmetic on saved times in range
static const int64_t CLOCK_SLACK = 24 * 60 * 60;

void Report::Text(const char* key, const std::string& value)
{
    Field field;
    field.key = key;
    field.type = Field::TYPE_TEXT;
    field.text = value;
    field.number = 0;
    field.flag = false;
    fields.push_back(field);
}

void Report::Number(const char* key, double value)
{
    Field field;
    field.key = key;
    field.type = Field::TYPE_NUMBER;
    field.number = value;
    field.flag = false;
    fields.push_back(field);
}

void Report::Flag(const char* key, bool value)
{
    Field field;
    field.key = key;
    field.type = Field::TYPE_FLAG;
    field.number = 0;
    field.flag = value;
    fields.push_back(field);
}

const char* CheckPurchase(Purchase* p)
{
    if (p->product_id.empty() || p->product_id.size() > MAX_FIELD)
        return "product_id must be 1-255 bytes";

    if (p->currency.size() != 3)
        return "currency must be three letters";

    for (size_t i = 0; i < 3; ++i)
    {
        char c = p->currency[i];

        if (c >= 'a' && c <= 'z')
            p->currency[i] = (char)(c - 'a' + 'A');
        else if (c < 'A' || c > 'Z')
            return "currency must be three letters";
    }

    if (!(p->price >= 0 && p->price <= MAX_PRICE))
        return "price must be a number from 0 to 1e9";

    if (p->quantity < 1 || p->quantity > MAX_QUANTITY)
        return "quantity must be an integer from 1 to 1000000";

    if (p->customer_user_id.size() > MAX_FIELD)
        return "customer_user_id must be at most 255 bytes";

    return 0;
}

std::string UrlEncode(const std::string& value)
{
    static const char* HEX = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size());

    for (size_t i = 0; i < value.size(); ++i)
    {
        unsigned char c = (unsigned char)value[i];

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
            c == '_' || c == '~')
        {
            out.push_back((char)c);
        }
        else
        {
            out.push_back('%');
            out.push_back(HEX[c >> 4]);
            out.push_back(HEX[c & 15]);
        }
    }

    return out;
}

static int HexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

static bool UrlDecode(const std::string& value, std::string* out)
{
    out->clear();

    for (size_t i = 0; i < value.size(); ++i)
    {
        if (value[i] != '%')
        {
            out->push_back(value[i]);
            continue;
        }

        if (i + 2 >= value.size())
            return false;

        int high = HexDigit(value[i + 1]);
        int low = HexDigit(value[i + 2]);

        if (high < 0 || low < 0)
            return false;

        out->push_back((char)(high * 16 + low));
        i += 2;
    }

    return true;
}

// printf and strtod follow the C locale, which any library in the game may change: "0,99" would be a wrong price in
// the request and a broken line in the file
static char LocalePoint()
{
    char buffer[8];
    snprintf(buffer, sizeof(buffer), "%.1f", 0.5);
    return buffer[1];
}

static std::string FormatDouble(const char* format, double value)
{
    char buffer[64];
    snprintf(buffer, sizeof(buffer), format, value);
    char point = LocalePoint();

    for (char* p = buffer; *p; ++p)
    {
        if (*p == point)
            *p = '.';
    }

    return buffer;
}

std::string FormatPrice(double price)
{
    return FormatDouble("%.14g", price);
}

static std::string FormatNumber(double value)
{
    return FormatDouble("%.17g", value);
}

static std::string FormatInt(int64_t value)
{
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%lld", (long long)value);
    return buffer;
}

static bool ParseInt(const std::string& text, int64_t* out)
{
    if (text.empty())
        return false;

    char* end = 0;
    long long value = strtoll(text.c_str(), &end, 10);

    if (*end != 0)
        return false;

    *out = (int64_t)value;
    return true;
}

static bool ParseNumber(const std::string& text, double* out)
{
    if (text.empty())
        return false;

    std::string local = text;
    char point = LocalePoint();

    for (size_t i = 0; i < local.size(); ++i)
    {
        if (local[i] == '.')
            local[i] = point;
    }

    char* end = 0;
    double value = strtod(local.c_str(), &end);

    if (*end != 0 || !(value == value))
        return false;

    *out = value;
    return true;
}

static int StatusAt(const std::string& data, size_t pos)
{
    // HTTP/1.1 200
    if (data.size() < pos + 12 || data.compare(pos, 5, "HTTP/") != 0 || data[pos + 8] != ' ')
        return 0;

    int status = 0;

    for (size_t i = pos + 9; i < pos + 12; ++i)
    {
        if (data[i] < '0' || data[i] > '9')
            return 0;

        status = status * 10 + (data[i] - '0');
    }

    return status;
}

// Content-Length of the headers between pos and end, -1 without one
static int64_t ContentLength(const std::string& data, size_t pos, size_t end)
{
    static const char* NAME = "content-length:";
    const size_t name_size = strlen(NAME);

    while ((pos = data.find("\r\n", pos)) != std::string::npos && pos < end)
    {
        pos += 2;
        size_t i = 0;

        while (i < name_size && pos + i < end)
        {
            char c = data[pos + i];

            if ((c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c) != NAME[i])
                break;

            ++i;
        }

        if (i < name_size)
            continue;

        size_t p = pos + name_size;

        while (p < end && data[p] == ' ')
            ++p;

        int64_t length = -1;

        while (p < end && data[p] >= '0' && data[p] <= '9' && length < 1000000000)
        {
            length = (length < 0 ? 0 : length) * 10 + (data[p] - '0');
            ++p;
        }

        return length;
    }

    return -1;
}

bool ParseAnswer(const std::string& data, int* status, std::string* body)
{
    size_t pos = 0;
    body->clear();

    for (;;)
    {
        *status = StatusAt(data, pos);
        size_t end = data.find("\r\n\r\n", pos);
        bool interim = *status >= 100 && *status < 200;

        if (end == std::string::npos)
        {
            if (interim)
                *status = 0;

            return false;
        }

        if (interim)
        {
            pos = end + 4;
            continue;
        }

        body->assign(data, end + 4, std::string::npos);
        int64_t length = ContentLength(data, pos, end);
        return *status == 204 || (length >= 0 && (int64_t)body->size() >= length);
    }
}

static bool IsWordByte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static void RedactOne(std::string* text, const std::string& secret)
{
    static const char* MASK = "***";
    size_t pos = 0;

    while (!secret.empty() && (pos = text->find(secret, pos)) != std::string::npos)
    {
        size_t end = pos + secret.size();
        bool whole = (pos == 0 || !IsWordByte((*text)[pos - 1])) && (end >= text->size() || !IsWordByte((*text)[end]));

        if (secret.size() < 8 && !whole)
        {
            ++pos;
            continue;
        }

        text->replace(pos, secret.size(), MASK);
        pos += strlen(MASK);
    }
}

void Redact(std::string* text, const std::vector<std::string>& secrets)
{
    for (size_t i = 0; i < secrets.size(); ++i)
    {
        RedactOne(text, UrlEncode(secrets[i]));
        RedactOne(text, secrets[i]);
    }
}

Queue::Queue()
    : m_Seed(0x9e3779b97f4a7c15ull)
    , m_NextRequest(0)
    , m_Ready(false)
    , m_Paused(false)
    , m_Permission(PERMISSION_UNKNOWN)
    , m_Failures(0)
    , m_NextTry(0)
    , m_InFlight(false)
    , m_InFlightRequest(0)
    , m_InFlightPrevious(STATUS_PENDING)
    , m_InFlightForced(false)
    , m_SentAt(0)
    , m_Dirty(false)
    , m_SaveAfter(0)
{
}

void Queue::SetSeed(uint64_t seed)
{
    m_Seed ^= seed;
}

// splitmix64: purchase ids only need to differ on one device
std::string Queue::NewId()
{
    for (;;)
    {
        m_Seed += 0x9e3779b97f4a7c15ull;
        uint64_t z = m_Seed;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z = z ^ (z >> 31);

        char buffer[17];
        snprintf(buffer, sizeof(buffer), "%016llx", (unsigned long long)z);

        if (FindItem(buffer) < 0)
            return buffer;
    }
}

int Queue::FindItem(const std::string& id) const
{
    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        if (m_Items[i].id == id)
            return (int)i;
    }

    return -1;
}

static bool Contains(const std::vector<std::string>& list, const std::string& value)
{
    for (size_t i = 0; i < list.size(); ++i)
    {
        if (list[i] == value)
            return true;
    }

    return false;
}

// Oldest first: a pending purchase, or an unknown one flush_s2s(true) was called for
int Queue::FindNext() const
{
    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        const Item& item = m_Items[i];

        if (item.status == STATUS_PENDING)
            return (int)i;

        if (item.status == STATUS_UNKNOWN && Contains(m_ForceIds, item.id))
            return (int)i;
    }

    return -1;
}

void Queue::FillDropped(Report* report, const Item& item, const char* reason)
{
    report->event = "s2s_dropped";
    report->Text("id", item.id);
    report->Text("product_id", item.purchase.product_id);
    report->Text("status", item.status == STATUS_UNKNOWN ? "unknown" : "pending");
    report->Number("attempts", item.attempts);
    report->Text("reason", reason);
}

void Queue::Drop(size_t index, const char* reason)
{
    Report report;
    FillDropped(&report, m_Items[index], reason);
    PushReport(report);
    m_Items.erase(m_Items.begin() + index);
    m_Dirty = true;
}

void Queue::SetPermission(Permission permission, double now)
{
    bool allowed_now = permission == PERMISSION_ALLOWED && m_Permission != PERMISSION_ALLOWED;
    m_Permission = permission;

    if (permission == PERMISSION_DENIED)
    {
        m_ForceIds.clear();

        // A request already on its way cannot be called back; its purchase was taken with permission anyway
        for (size_t i = m_Items.size(); i-- > 0;)
        {
            if (!m_Items[i].consented && !(m_InFlight && m_Items[i].id == m_InFlightItem))
                Drop(i, "no_consent");
        }
    }

    if (permission != PERMISSION_ALLOWED)
        return;

    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        if (!m_Items[i].consented)
        {
            m_Items[i].consented = true;
            m_Dirty = true;
        }

        if (m_Items[i].postponed == POSTPONED_NO_CONSENT)
            m_Items[i].postponed = POSTPONED_NONE;
    }

    if (allowed_now)
        Wake(now);
}

void Queue::OnLoadFailed(const std::string& error)
{
    ReportError("load_failed", 0, 0, error);
}

void Queue::PushReport(const Report& report)
{
    m_Reports.push_back(report);
}

void Queue::ReportError(const char* reason, const Item* item, int status, const std::string& message)
{
    Report report;
    report.event = "s2s_error";
    report.Text("reason", reason);

    if (item)
    {
        report.Text("id", item->id);
        report.Text("product_id", item->purchase.product_id);
    }

    report.Number("status", status);
    report.Text("message", message);
    PushReport(report);
}

void Queue::Postpone(Item* item, int reason)
{
    if (item->postponed == reason)
        return;

    item->postponed = reason;

    Report report;
    report.event = "s2s_postponed";
    report.Text("id", item->id);
    report.Text("reason", POSTPONED_NAMES[reason]);
    report.Number("queue", (double)m_Items.size());
    PushReport(report);
}

// 15 s, doubling, at most 300 s
void Queue::Retry(double now)
{
    if (m_Failures < 16)
        ++m_Failures;

    double delay = S2S_BACKOFF_MIN * (double)(1u << (m_Failures - 1));
    m_NextTry = now + (delay < S2S_BACKOFF_MAX ? delay : S2S_BACKOFF_MAX);
}

void Queue::Load(const std::string& data, int64_t wall, bool retry_unknown)
{
    // Never written by the extension: a power loss can leave a file without its contents
    if (data.empty())
    {
        ReportError("load_failed", 0, 0, "the file is empty");
        return;
    }

    size_t start = 0;
    bool header = false;
    bool changed = false;
    uint32_t bad = 0;

    while (start < data.size())
    {
        size_t end = data.find('\n', start);

        if (end == std::string::npos)
            end = data.size();

        std::string line = data.substr(start, end - start);
        start = end + 1;

        if (!header)
        {
            if (line != FILE_HEADER)
            {
                // Left as it is until the next purchase overwrites it
                ReportError("load_failed", 0, 0, "unknown file format");
                return;
            }

            header = true;
            continue;
        }

        if (line.empty())
            continue;

        Item item;
        item.created = 0;
        item.status = STATUS_PENDING;
        item.attempts = 0;
        item.resent = false;
        item.consented = false;
        item.postponed = POSTPONED_NONE;

        bool ok = true;
        bool has_status = false;
        bool has_price = false;
        bool has_created = false;
        size_t pos = 0;

        while (ok && pos <= line.size())
        {
            size_t amp = line.find('&', pos);

            if (amp == std::string::npos)
                amp = line.size();

            std::string pair = line.substr(pos, amp - pos);
            pos = amp + 1;
            size_t eq = pair.find('=');

            if (eq == std::string::npos)
            {
                ok = false;
                break;
            }

            std::string key = pair.substr(0, eq);
            std::string value;

            if (!UrlDecode(pair.substr(eq + 1), &value))
            {
                ok = false;
                break;
            }

            int64_t number = 0;

            if (key == "id")
                item.id = value;
            else if (key == "created")
                ok = has_created = ParseInt(value, &item.created) && item.created >= 0 && item.created <= MAX_TIME;
            else if (key == "product_id")
                item.purchase.product_id = value;
            else if (key == "currency")
                item.purchase.currency = value;
            else if (key == "customer_user_id")
                item.purchase.customer_user_id = value;
            else if (key == "quantity")
                ok = ParseInt(value, &item.purchase.quantity);
            else if (key == "price")
                ok = has_price = ParseNumber(value, &item.purchase.price);
            else if (key == "status")
            {
                has_status = value == "pending" || value == "unknown";
                item.status = value == "unknown" ? STATUS_UNKNOWN : STATUS_PENDING;
            }
            else if (key == "attempts")
            {
                ok = ParseInt(value, &number) && number >= 0 && number <= MAX_QUANTITY;
                item.attempts = (uint32_t)number;
            }
            else if (key == "resent")
                item.resent = value == "1";
            else if (key == "consent") // since 1.1.0, older versions skip it
                item.consented = value == "1";
            else if (key == "error")
                item.error = value;
        }

        ok = ok && has_status && has_price && has_created && !item.id.empty() && FindItem(item.id) < 0 &&
             CheckPurchase(&item.purchase) == 0;

        if (!ok)
        {
            ++bad;
            changed = true;
            continue;
        }

        // Saved while the clock was ahead: without this it would never expire
        if (item.created > wall + CLOCK_SLACK)
        {
            item.created = wall;
            changed = true;
        }

        if (wall - item.created > S2S_TTL)
        {
            Report report;
            report.event = "s2s_expired";
            report.Text("id", item.id);
            report.Text("product_id", item.purchase.product_id);
            report.Text("status", item.status == STATUS_UNKNOWN ? "unknown" : "pending");
            report.Number("attempts", item.attempts);
            PushReport(report);
            changed = true;
            continue;
        }

        // The one automatic resend of an unknown purchase, only when the game asked for it (s2s_retry_unknown), is
        // used right now: if this launch gets no answer either, the purchase stays unknown for good
        if (retry_unknown && item.status == STATUS_UNKNOWN && !item.resent)
        {
            item.resent = true;
            item.status = STATUS_PENDING;
            changed = true;

            Report report;
            report.event = "s2s_resend";
            report.Text("id", item.id);
            report.Text("product_id", item.purchase.product_id);
            report.Number("attempts", item.attempts);
            report.Text("error", item.error);
            PushReport(report);
        }

        m_Items.push_back(item);
    }

    if (bad > 0)
    {
        char message[64];
        snprintf(message, sizeof(message), "%u broken purchases dropped", bad);
        ReportError("load_failed", 0, 0, message);
    }

    if (!m_Items.empty())
    {
        Report report;
        report.event = "s2s_restored";
        report.Number("queue", (double)m_Items.size());
        PushReport(report);
    }

    if (changed)
        m_Dirty = true;
}

bool Queue::Push(const Purchase& purchase, int64_t wall, std::string* id, std::string* save, std::string* error)
{
    Purchase checked = purchase;
    const char* problem = CheckPurchase(&checked);

    if (problem)
    {
        *error = problem;
        return false;
    }

    const char* refused = 0;

    if (m_Permission == PERMISSION_DENIED)
    {
        refused = "no_consent";
        *error = "the player did not consent";
    }

    m_StagedReports.clear();
    m_Staged = m_Items;

    // A new purchase that can be sent for sure is worth more than an old one that may be recorded already
    if (!refused && m_Staged.size() >= S2S_MAX_ITEMS)
    {
        size_t i = 0;

        while (i < m_Staged.size() &&
               (m_Staged[i].status != STATUS_UNKNOWN || (m_InFlight && m_Staged[i].id == m_InFlightItem)))
            ++i;

        if (i < m_Staged.size())
        {
            Report report;
            FillDropped(&report, m_Staged[i], "queue_overflow");
            m_StagedReports.push_back(report);
            m_Staged.erase(m_Staged.begin() + i);
        }
        else
        {
            refused = "queue_overflow";
            *error = "the S2S queue is full";
        }
    }

    if (refused)
    {
        m_Staged.clear();

        Report report;
        report.event = "s2s_error";
        report.Text("reason", refused);
        report.Text("product_id", checked.product_id);
        report.Number("status", 0);
        report.Text("message", *error);
        report.Number("queue", (double)m_Items.size());
        PushReport(report);
        return false;
    }

    Item item;
    item.id = NewId();
    item.created = wall;
    item.purchase = checked;
    item.status = STATUS_PENDING;
    item.attempts = 0;
    item.resent = false;
    item.consented = m_Permission == PERMISSION_ALLOWED;
    item.postponed = POSTPONED_NONE;
    m_Staged.push_back(item);

    Report report;
    report.event = "s2s_queued";
    report.Text("id", item.id);
    report.Text("product_id", checked.product_id);
    report.Text("currency", checked.currency);
    report.Number("quantity", (double)checked.quantity);
    report.Number("price", checked.price);
    report.Number("queue", (double)m_Staged.size());
    m_StagedReports.push_back(report);

    *id = item.id;
    *save = SerializeItems(m_Staged);
    return true;
}

void Queue::CommitPush(double now)
{
    m_Items.swap(m_Staged);
    m_Staged.clear();

    for (size_t i = 0; i < m_StagedReports.size(); ++i)
        PushReport(m_StagedReports[i]);

    m_StagedReports.clear();
    m_Dirty = false;
    Wake(now);
}

void Queue::AbortPush(const std::string& error)
{
    ReportError("save_failed", &m_Staged.back(), 0, error);
    m_Staged.clear();
    m_StagedReports.clear();
}

void Queue::SetReady(bool ready, double now)
{
    m_Ready = ready;

    if (ready)
        m_NextTry = now;
}

void Queue::Wake(double now)
{
    if (!m_Paused)
        m_NextTry = now;
}

void Queue::Flush(bool force, double now)
{
    m_Paused = false;
    m_NextTry = now;

    if (!force || m_Permission == PERMISSION_DENIED)
        return;

    // The list is fixed here: a purchase that becomes unknown later, the one in flight included, needs a new call
    m_ForceIds.clear();

    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        if (m_Items[i].status == STATUS_UNKNOWN && !(m_InFlight && m_Items[i].id == m_InFlightItem))
            m_ForceIds.push_back(m_Items[i].id);
    }
}

void Queue::Tick(int64_t wall, double now)
{
    (void)now;

    for (size_t i = 0; i < m_Items.size();)
    {
        Item& item = m_Items[i];

        if ((m_InFlight && item.id == m_InFlightItem) || wall - item.created <= S2S_TTL)
        {
            ++i;
            continue;
        }

        Report report;
        report.event = "s2s_expired";
        report.Text("id", item.id);
        report.Text("product_id", item.purchase.product_id);
        report.Text("status", item.status == STATUS_UNKNOWN ? "unknown" : "pending");
        report.Number("attempts", item.attempts);
        PushReport(report);

        m_Items.erase(m_Items.begin() + i);
        m_Dirty = true;
    }

    if (m_Ready && m_Permission != PERMISSION_DENIED)
        return;

    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        if (m_Items[i].status == STATUS_PENDING)
        {
            Postpone(&m_Items[i], m_Ready ? POSTPONED_NO_CONSENT : POSTPONED_NOT_INITIALIZED);
            break;
        }
    }
}

bool Queue::WantsSend(double now)
{
    if (!m_Ready || m_Permission != PERMISSION_ALLOWED || m_InFlight || m_Paused || now < m_NextTry)
        return false;

    return FindNext() >= 0;
}

static void Param(std::string* query, const char* key, const std::string& value)
{
    if (!query->empty())
        query->push_back('&');

    query->append(key);
    query->push_back('=');
    query->append(UrlEncode(value));
}

bool Queue::StartSend(const Identity& identity, double now, Request* out, std::string* save)
{
    if (!m_Ready || m_Permission != PERMISSION_ALLOWED || m_InFlight)
        return false;

    int index = FindNext();

    if (index < 0)
        return false;

    Item& item = m_Items[index];

    // Without it Tenjin cannot tie the purchase to an install: wait instead of sending it in vain
    if (identity.installation_id.empty())
    {
        Postpone(&item, POSTPONED_NO_INSTALLATION_ID);
        Retry(now);
        return false;
    }

    item.postponed = POSTPONED_NONE;
    m_InFlightPrevious = item.status;

    m_InFlightForced = item.status == STATUS_UNKNOWN;

    if (m_InFlightForced)
        m_ForceIds.erase(std::find(m_ForceIds.begin(), m_ForceIds.end(), item.id));

    // Marked before the request leaves: if the app dies during it, the purchase must come back as unknown
    item.status = STATUS_UNKNOWN;
    item.attempts += 1;

    const Purchase& p = item.purchase;
    std::string query;
    Param(&query, "analytics_installation_id", identity.installation_id);
    Param(&query, "advertising_id", identity.advertising_id);

    // Required by Tenjin on iOS, unknown on Android
    if (!identity.vendor_id.empty())
        Param(&query, "developer_device_id", identity.vendor_id);

    Param(&query, "customer_user_id", p.customer_user_id);
    Param(&query, "bundle_id", identity.bundle_id);
    Param(&query, "platform", identity.platform);
    Param(&query, "os_version", identity.os_version);
    Param(&query, "app_version", identity.app_version);
    Param(&query, "sdk_version", "server");
    Param(&query, "product_id", p.product_id);
    Param(&query, "price", FormatPrice(p.price));
    Param(&query, "quantity", FormatInt(p.quantity));
    Param(&query, "currency", p.currency);
    Param(&query, "os_version_release", identity.os_version_release);
    Param(&query, "locale", identity.locale);
    Param(&query, "device_model", identity.device_model);

    if (++m_NextRequest == 0)
        m_NextRequest = 1;

    out->id = m_NextRequest;
    out->query = query;
    out->customer_user_id = p.customer_user_id;

    m_InFlight = true;
    m_InFlightRequest = out->id;
    m_InFlightItem = item.id;
    m_SentAt = now;

    *save = Serialize();
    m_Dirty = false;

    Report report;
    report.event = "s2s_send";
    report.Text("id", item.id);
    report.Text("product_id", p.product_id);
    report.Number("attempts", item.attempts);
    report.Flag("has_advertising_id", !identity.advertising_id.empty());
    report.Flag("has_customer_user_id", !p.customer_user_id.empty());
    m_SendReport = report;
    return true;
}

void Queue::ConfirmSend(uint32_t request)
{
    if (m_InFlight && request == m_InFlightRequest)
        PushReport(m_SendReport);
}

void Queue::AbortSend(uint32_t request, const std::string& error, double now)
{
    if (!m_InFlight || request != m_InFlightRequest)
        return;

    m_InFlight = false;
    int index = FindItem(m_InFlightItem);

    if (index < 0)
        return;

    Item& item = m_Items[index];
    item.status = m_InFlightPrevious;
    item.attempts -= 1;

    if (m_InFlightForced)
        m_ForceIds.push_back(item.id);

    // Whatever else was waiting for the file is still not on disk
    m_Dirty = true;
    m_SaveAfter = now + S2S_BACKOFF_MIN;
    ReportError("save_failed", &item, 0, error);
    Retry(now);
}

void Queue::OnResult(uint32_t request, int status, bool sent, const std::string& body, double now)
{
    if (!m_InFlight || request != m_InFlightRequest)
        return;

    m_InFlight = false;
    int index = FindItem(m_InFlightItem);

    if (index < 0)
        return;

    Item& item = m_Items[index];
    std::string kept = body.substr(0, S2S_MAX_BODY);
    const char* outcome;
    std::string error;

    if (status >= 200 && status < 300)
        outcome = "accepted";
    else if (status == 0 && !sent)
        outcome = "retry";
    else if (status == 408 || status == 429)
        outcome = "retry";
    else if (status == 400 || status == 413 || status == 414 || status == 422)
        outcome = "rejected";
    else if (status >= 300 && status < 500)
        outcome = "stopped";
    else
        outcome = "unknown";

    if (status == 0)
        error = sent ? "no answer" : "no connection";
    else if (strcmp(outcome, "accepted") != 0)
        error = "http_" + FormatInt(status);

    Report report;
    report.event = "s2s_result";
    report.Text("id", item.id);
    report.Text("product_id", item.purchase.product_id);
    report.Number("status", status);
    report.Flag("sent", sent);
    report.Text("outcome", outcome);
    report.Number("time", now - m_SentAt);
    report.Number("attempts", item.attempts);
    report.Text("body", kept);
    report.Text("error", error);
    PushReport(report);

    m_Dirty = true;

    if (strcmp(outcome, "accepted") == 0)
    {
        m_Items.erase(m_Items.begin() + index);
        m_Failures = 0;
        m_NextTry = now;
        return;
    }

    item.error = error;

    // Nothing reached Tenjin: back to what it was. An unknown purchase sent by force stays unknown, the
    // earlier attempt may still have been recorded
    if (strcmp(outcome, "retry") == 0)
    {
        item.status = m_InFlightPrevious;
        Retry(now);
        return;
    }

    if (strcmp(outcome, "rejected") == 0)
    {
        ReportError("rejected", &item, status, kept);
        m_Items.erase(m_Items.begin() + index);
        return;
    }

    if (strcmp(outcome, "stopped") == 0)
    {
        item.status = m_InFlightPrevious;
        m_Paused = true;
        ReportError("stopped", &item, status, kept);
        return;
    }

    // unknown: already marked, nothing more in this session
}

bool Queue::TakeSave(double now, std::string* data)
{
    if (!m_Dirty || now < m_SaveAfter)
        return false;

    *data = Serialize();
    m_Dirty = false;
    return true;
}

void Queue::OnSaveFailed(const std::string& error, double now)
{
    m_Dirty = true;
    m_SaveAfter = now + S2S_BACKOFF_MIN;
    ReportError("save_failed", 0, 0, error);
}

bool Queue::TakeReport(Report* out)
{
    if (m_Reports.empty())
        return false;

    *out = m_Reports.front();
    m_Reports.erase(m_Reports.begin());
    return true;
}

State Queue::GetState() const
{
    State state;
    state.total = (uint32_t)m_Items.size();
    state.pending = 0;
    state.unknown = 0;
    state.sending = m_InFlight;
    state.paused = m_Paused;

    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        if (m_Items[i].status == STATUS_PENDING)
            ++state.pending;
        else
            ++state.unknown;
    }

    // The purchase in flight is marked unknown on disk, but it is still being sent
    if (m_InFlight && m_InFlightPrevious == STATUS_PENDING)
    {
        --state.unknown;
        ++state.pending;
    }

    return state;
}

std::string Queue::Serialize() const
{
    return SerializeItems(m_Items);
}

std::string Queue::SerializeItems(const std::vector<Item>& items)
{
    std::string out = FILE_HEADER;
    out.push_back('\n');

    for (size_t i = 0; i < items.size(); ++i)
    {
        const Item& item = items[i];
        std::string line;
        Param(&line, "id", item.id);
        Param(&line, "created", FormatInt(item.created));
        Param(&line, "product_id", item.purchase.product_id);
        Param(&line, "currency", item.purchase.currency);
        Param(&line, "quantity", FormatInt(item.purchase.quantity));
        Param(&line, "price", FormatNumber(item.purchase.price));
        Param(&line, "customer_user_id", item.purchase.customer_user_id);
        Param(&line, "status", item.status == STATUS_UNKNOWN ? "unknown" : "pending");
        Param(&line, "attempts", FormatInt(item.attempts));
        Param(&line, "resent", item.resent ? "1" : "0");
        Param(&line, "consent", item.consented ? "1" : "0");
        Param(&line, "error", item.error);
        out.append(line);
        out.push_back('\n');
    }

    return out;
}

} // namespace dmTenjin
