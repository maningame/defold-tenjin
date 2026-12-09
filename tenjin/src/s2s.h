// S2S purchase queue: purchases that bypass the store SDK path, sent to Tenjin's REST endpoint. Plain C++, no
// engine headers, so the host tests build it as is. It does no I/O itself: the glue (tenjin.cpp) feeds it time,
// device ids and answers, and takes requests, file contents and reports out of it. Rules: SPEC.md, "S2S queue".
#ifndef DM_TENJIN_S2S_H
#define DM_TENJIN_S2S_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace dmTenjin
{

static const uint32_t S2S_MAX_ITEMS = 50;
static const int64_t S2S_TTL = 7 * 24 * 60 * 60;
static const double S2S_BACKOFF_MIN = 15.0;
static const double S2S_BACKOFF_MAX = 300.0;
static const size_t S2S_MAX_BODY = 300;
static const size_t MAX_FIELD = 255;
static const int64_t MAX_QUANTITY = 1000000;
static const double MAX_PRICE = 1e9;

struct Purchase
{
    std::string product_id;
    std::string currency;
    std::string customer_user_id;
    int64_t quantity;
    double price;

    Purchase() : quantity(1), price(0) {}
};

// Null when the purchase is fine (the currency is upper-cased), otherwise the reason
const char* CheckPurchase(Purchase* purchase);

// What a request needs from the device at the moment it is sent
struct Identity
{
    std::string installation_id;
    std::string advertising_id;
    std::string bundle_id;
    std::string platform;
    std::string os_version;
    std::string os_version_release;
    std::string app_version;
    std::string locale;
    std::string device_model;
};

struct Field
{
    enum Type
    {
        TYPE_TEXT,
        TYPE_NUMBER,
        TYPE_FLAG,
    };

    std::string key;
    Type type;
    std::string text;
    double number;
    bool flag;
};

// One listener event (SPEC.md, "Listener events")
struct Report
{
    std::string event;
    std::vector<Field> fields;

    void Text(const char* key, const std::string& value);
    void Number(const char* key, double value);
    void Flag(const char* key, bool value);
};

struct Request
{
    uint32_t id;
    std::string query; // without api_key
};

struct State
{
    uint32_t total;
    uint32_t pending;
    uint32_t unknown;
    bool sending;
    bool paused;
};

// RFC 3986: unreserved characters stay, everything else becomes %XX
std::string UrlEncode(const std::string& value);
// %.14g, as Lua 5.1 prints numbers
std::string FormatPrice(double price);

class Queue
{
public:
    Queue();

    void SetSeed(uint64_t seed);

    // The saved queue, once at launch: drops expired purchases, gives unknown ones their one resend
    void Load(const std::string& data, int64_t wall);

    // Stores the purchase and returns its id; false and the reason when the queue is full or the purchase is bad
    bool Push(const Purchase& purchase, int64_t wall, double now, std::string* id, std::string* error);

    // init done: sending may start
    void SetReady(bool ready, double now);
    bool IsReady() const { return m_Ready; }

    // App activation, a new purchase: try at once unless sending is stopped
    void Wake(double now);
    // flush_s2s: lifts the stop, tries at once; force also sends unknown purchases, each once per call
    void Flush(bool force, double now);

    void Tick(int64_t wall, double now);

    // A purchase is due and nothing is in flight
    bool WantsSend(double now);

    // Takes the next purchase, marks it unknown and returns the request with the file contents that must be
    // written before the request leaves. False when nothing goes (the reason is reported)
    bool StartSend(const Identity& identity, double now, Request* out, std::string* save);
    // The file could not be written: the request does not leave, the purchase goes back as it was
    void AbortSend(uint32_t request, const std::string& error, double now);
    // sent: the request reached the socket. body: at most S2S_MAX_BODY bytes are kept
    void OnResult(uint32_t request, int status, bool sent, const std::string& body, double now);

    // The file contents when something changed; after a failed write the next try waits a little
    bool TakeSave(double now, std::string* data);
    void OnSaveFailed(const std::string& error, double now);

    bool TakeReport(Report* out);

    State GetState() const;
    std::string Serialize() const;

private:
    // Not "Status": Xlib defines it as a macro on Linux
    enum ItemStatus
    {
        STATUS_PENDING = 0,
        STATUS_UNKNOWN = 1,
    };

    struct Item
    {
        std::string id;
        int64_t created;
        Purchase purchase;
        ItemStatus status;
        uint32_t attempts;
        bool resent;
        std::string error;
        int postponed; // last postponed reason reported, not saved
    };

    int FindNext();
    int FindItem(const std::string& id) const;
    void Postpone(Item* item, int reason);
    void Retry(double now);
    void ReportError(const char* reason, const Item* item, int status, const std::string& message);
    void PushReport(const Report& report);
    std::string NewId();

    std::vector<Item> m_Items;
    std::vector<std::string> m_ForceTried;
    std::vector<Report> m_Reports;

    uint64_t m_Seed;
    uint32_t m_NextRequest;

    bool m_Ready;
    bool m_Paused;
    bool m_Force;
    uint32_t m_Failures;
    double m_NextTry;

    bool m_InFlight;
    uint32_t m_InFlightRequest;
    std::string m_InFlightItem;
    ItemStatus m_InFlightPrevious;
    double m_SentAt;

    bool m_Dirty;
    double m_SaveAfter;
};

} // namespace dmTenjin

#endif
