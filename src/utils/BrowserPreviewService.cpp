#if defined(__APPLE__) || defined(_WIN32)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif
#include "BrowserPreviewService.h"
#include "BrowserPreviewDecode.h"
#include "FluxPlayer/utils/CurlTrust.h"
#include <cstring>
#include <sstream>

namespace FluxPlayer {
namespace {
using Clock = std::chrono::steady_clock;
using State = BrowserCard::Preview;
constexpr size_t prefix = 2*1024*1024, indexLimit = 512*1024;

struct Deadline {
    std::atomic<uint64_t>& active;
    uint64_t serial;
    Clock::time_point end = Clock::now()+std::chrono::seconds(5);
    static int stopped(void* opaque) {
        auto& d = *static_cast<Deadline*>(opaque);
        return d.active.load()!=d.serial || Clock::now()>=d.end;
    }
};

// The page controls the candidate URL. Check the actual socket address, not
// just the hostname, and never use a proxy, redirects or browser cookies.
curl_socket_t openPublic(void*, curlsocktype purpose, curl_sockaddr* address) {
    if (purpose!=CURLSOCKTYPE_IPCXN || address->family!=AF_INET) return CURL_SOCKET_BAD;
    const auto& dst = *reinterpret_cast<const sockaddr_in*>(&address->addr);
    const auto* ip = reinterpret_cast<const uint8_t*>(&dst.sin_addr);
    if ((ntohs(dst.sin_port)!=80 && ntohs(dst.sin_port)!=443) || !ip[0] || ip[0]==10 || ip[0]==127 || ip[0]>=224 ||
        (ip[0]==100 && ip[1]>=64 && ip[1]<128) || (ip[0]==169 && ip[1]==254) ||
        (ip[0]==172 && ip[1]>=16 && ip[1]<32) || (ip[0]==192 && (ip[1]==168 || (ip[1]==0 && ip[2]<=2) || (ip[1]==88 && ip[2]==99))) ||
        (ip[0]==198 && (ip[1]==18 || ip[1]==19 || (ip[1]==51 && ip[2]==100))) || (ip[0]==203 && ip[1]==0 && ip[2]==113))
        return CURL_SOCKET_BAD;
    return socket(address->family,address->socktype,address->protocol);
}

struct Response {
    std::vector<uint8_t> bytes;
    size_t limit;
    int64_t start = -1, total = 0;
    static size_t write(char* data,size_t size,size_t count,void* opaque) {
        auto& r = *static_cast<Response*>(opaque);
        const auto n = std::min(r.limit-r.bytes.size(),size*count);
        r.bytes.insert(r.bytes.end(),data,data+n);
        return n;
    }
    static size_t header(char* data,size_t size,size_t count,void* opaque) {
        auto& r = *static_cast<Response*>(opaque);
        const size_t n = size*count;
        if (n>14 && n<128) {
            std::string line(data,n);
            for (char& c : line) if (c>='A' && c<='Z') c+='a'-'A';
            if (line.rfind("content-range:",0)==0) {
                std::istringstream values(line.substr(14));
                std::string unit;
                char dash, slash;
                int64_t begin, end, length;
                if (values>>unit>>begin>>dash>>end>>slash>>length && unit=="bytes" && dash=='-' && slash=='/' &&
                    begin>=0 && begin<=end && end<length && length<(int64_t(1)<<48)) {
                    r.start=begin; r.total=length;
                }
            }
        }
        return n;
    }
};

bool http(const std::string& url) {
    if (url.size()>32768 || (url.rfind("https://",0)!=0 && url.rfind("http://",0)!=0)) return false;
    const auto start = url.find("://")+3;
    const auto end = url.find_first_of("/?#",start);
    return start<url.size() && start!=end && url.find('@',start)>=end && url.find_first_of("\r\n\\\0",0,4)==std::string::npos;
}

bool fetch(Deadline& deadline,const std::string& url,const std::string& headers,Response& out,int64_t start=0) {
    static const bool initialized = curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
    if (!initialized || !http(url) || Deadline::stopped(&deadline)) return false;
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> easy(curl_easy_init(),curl_easy_cleanup);
    std::unique_ptr<CURLM,decltype(&curl_multi_cleanup)> multi(curl_multi_init(),curl_multi_cleanup);
    auto* handle = easy.get();
    if (!handle || !multi || configureCurlTrust(handle) != CURLE_OK) return false;
    const auto range = std::to_string(start)+"-"+std::to_string(start+out.limit-1);
    if (curl_easy_setopt(handle,CURLOPT_URL,url.c_str())!=CURLE_OK ||
        curl_easy_setopt(handle,CURLOPT_OPENSOCKETFUNCTION,openPublic)!=CURLE_OK ||
        curl_easy_setopt(handle,CURLOPT_PROXY,"")!=CURLE_OK) return false;
    curl_easy_setopt(handle,CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);
    curl_easy_setopt(handle,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(handle,CURLOPT_RANGE,range.c_str());
    curl_easy_setopt(handle,CURLOPT_CONNECTTIMEOUT_MS,2000L);
    curl_easy_setopt(handle,CURLOPT_WRITEFUNCTION,Response::write);
    curl_easy_setopt(handle,CURLOPT_WRITEDATA,&out);
    curl_easy_setopt(handle,CURLOPT_HEADERFUNCTION,Response::header);
    curl_easy_setopt(handle,CURLOPT_HEADERDATA,&out);
    std::istringstream lines(headers);
    for (std::string line; std::getline(lines,line);) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        if (line.find('\r')!=std::string::npos || line.size()>4096) continue;
        if (line.rfind("User-Agent: ",0)==0) curl_easy_setopt(handle,CURLOPT_USERAGENT,line.c_str()+12);
        if (line.rfind("Referer: ",0)==0 && http(line.substr(9))) {
            // Origin only: never relay page paths, query credentials or fragments.
            auto ref = line.substr(9);
            ref = ref.substr(0,ref.find_first_of("/?#",ref.find("://")+3))+"/";
            curl_easy_setopt(handle,CURLOPT_REFERER,ref.c_str());
        }
    }
    out.bytes.reserve(out.limit);
    if (curl_multi_add_handle(multi.get(),handle)!=CURLM_OK) return false;
    int running=1;
    while (!Deadline::stopped(&deadline) && running) {
        if (curl_multi_perform(multi.get(),&running)!=CURLM_OK || !running) break;
        int fds=0;
        if (curl_multi_wait(multi.get(),nullptr,0,50,&fds)!=CURLM_OK) break;
        if (!fds) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    long status=0;
    curl_easy_getinfo(handle,CURLINFO_RESPONSE_CODE,&status);
    int remaining=0;
    auto* msg = curl_multi_info_read(multi.get(),&remaining);
    const bool done = msg && msg->msg==CURLMSG_DONE && (msg->data.result==CURLE_OK ||
        (msg->data.result==CURLE_WRITE_ERROR && out.bytes.size()==out.limit));
    curl_multi_remove_handle(multi.get(),handle);
    return done && !out.bytes.empty() && !Deadline::stopped(&deadline) &&
        ((status==200 && !start) || (status==206 && out.start==start));
}

std::string relativeTo(const std::string& base,const std::string& path) {
    if (http(path)) return path;
    if (path.empty() || path.find(':')!=std::string::npos || path.rfind("//",0)==0) return {};
    const auto origin = base.substr(0,base.find_first_of("/?#",base.find("://")+3));
    if (path.front()=='/') return origin+path;
    const auto clean = base.substr(0,base.find_first_of("?#"));
    return (clean==origin ? origin+"/" : clean.substr(0,clean.rfind('/')+1))+path;
}

std::vector<uint8_t> extract(Deadline& d,std::string url,const std::string& headers,bool hls,PreviewInfo& info) {
    PreviewBytes input;
    // One optional master, one media playlist and a single clear segment.
    // Do not let the HLS demuxer recursively follow arbitrary page URLs.
    for (int level=0; hls && level<2; ++level) {
        Response playlist{{},128*1024};
        if (!fetch(d,url,headers,playlist)) return {};
        const std::string text(playlist.bytes.begin(),playlist.bytes.end());
        if (text.rfind("#EXTM3U",0)!=0 || text.find("#EXT-X-KEY")!=std::string::npos ||
            text.find("#EXT-X-BYTERANGE")!=std::string::npos || text.find("#EXT-X-SESSION-KEY")!=std::string::npos) return {};
        std::istringstream lines(text);
        std::string path;
        for (std::string line; std::getline(lines,line);) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            if (line.rfind("#EXT-X-MAP:",0)==0) {
                const auto pos = line.find("URI=\"");
                if (pos==std::string::npos || !input.head.empty() || line.find("BYTERANGE")!=std::string::npos) return {};
                const auto end = line.find('"',pos+5);
                Response init{{},128*1024};
                if (end==std::string::npos || !fetch(d,relativeTo(url,line.substr(pos+5,end-pos-5)),headers,init)) return {};
                input.head=std::move(init.bytes);
            }
            if (!line.empty() && line.front()!='#') { path=relativeTo(url,line); break; }
        }
        if (path.empty()) return {};
        url=path;
        if (text.find("#EXT-X-STREAM-INF:")==std::string::npos) break;
        if (level==1) return {};
    }
    Response body{{},prefix};
    if (!fetch(d,url,headers,body)) return {};
    if (input.head.empty()) input.head=std::move(body.bytes);
    else input.head.insert(input.head.end(),body.bytes.begin(),body.bytes.end());
    input.size=static_cast<int64_t>(input.head.size());
    if (!hls && body.total>input.size) input.size=body.total;
    AVIOInterruptCB interrupt{Deadline::stopped,&d};
    auto result = decodeBrowserPreview(input,interrupt,&info);
    if (!result.empty() || input.size<=static_cast<int64_t>(input.head.size()) || Deadline::stopped(&d)) return result;
    // Non-faststart MOV/MP4 can store moov at the end of the file.
    const auto count = std::min<size_t>(indexLimit,input.size-input.head.size());
    Response tail{{},count};
    if (!fetch(d,url,headers,tail,input.size-static_cast<int64_t>(count)) || tail.total!=input.size || tail.bytes.size()!=count) return {};
    input.tail=std::move(tail.bytes);
    return decodeBrowserPreview(input,interrupt,&info);
}

bool eligible(const BrowserCard& card) {
    const auto& s = card.stream;
    return card.rgba.empty() && s.webMedia==WebMediaState::Native && s.cctvProtection==CctvProtectionMode::None && http(s.videoUrl);
}
} // namespace

BrowserPreviewService::~BrowserPreviewService() {
    cancel();
    { std::lock_guard<std::mutex> lock(mutex_); stopping_=true; }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void BrowserPreviewService::cancel() {
    active_=0;
    first_=retry_=automatic_=0;
    std::lock_guard<std::mutex> lock(mutex_);
    task_.reset();
    ready_=false;
    pixels_.clear();
}

void BrowserPreviewService::retry(BrowserMediaCatalog& catalog,int slot) {
    if (static_cast<size_t>(slot)>=catalog.cards.size()) return;
    auto& card=catalog.cards[slot];
    if (!eligible(card) || card.preview==State::Loading) return;
    if (!card.serial) card.serial=++sequence_;
    retry_=card.serial;
    card.preview=State::Waiting;
}

bool BrowserPreviewService::tick(BrowserMediaCatalog& catalog) {
    if (catalog.cards.empty()) { if (first_) cancel(); return false; }
    bool changed=false;
    for (auto& card:catalog.cards) if (!card.serial) card.serial=++sequence_;
    if (first_!=catalog.cards.front().serial) {
        const auto manual=retry_;
        cancel();
        retry_=manual;
        first_=catalog.cards.front().serial;
        start_=Clock::now()+std::chrono::milliseconds(450);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto current=active_.load();
    for (auto& card:catalog.cards) {
        if (card.preview!=State::Loading) continue;
        if (current!=card.serial) { card.preview=State::Waiting; continue; }
        if (!eligible(card)) { active_=0; task_.reset(); ready_=false; }
        else if (ready_) {
            card.rgba=std::move(pixels_);
            if (!card.rgba.empty()) {
                if (!card.videoWidth) { card.videoWidth=width_; card.videoHeight=height_; }
                if (!card.seconds && !card.stream.duration) card.seconds=duration_;
            }
            card.preview=card.rgba.empty()?State::Failed:State::Waiting;
            ready_=false; active_=0; changed=true;
        } else if (!retry_) return false;
        else { active_=0; card.preview=State::Waiting; }
    }
    if (active_!=0) { active_=0; ready_=false; task_.reset(); }
    if (!retry_ && Clock::now()<start_) return changed;
    auto ids=catalog.rows();
    if (catalog.pinned>=0) ids.insert(ids.begin(),catalog.pinned);
    for (int slot:ids) {
        if (static_cast<size_t>(slot)>=catalog.cards.size()) continue;
        auto& card=catalog.cards[slot];
        if (card.preview!=State::Waiting || (retry_ && retry_!=card.serial)) continue;
        if (!retry_ && Clock::now()<card.browserUntil) continue;
        if (!eligible(card) || (!retry_ && (automatic_>=8 || card.background))) {
            if (card.rgba.empty()) { card.preview=State::Deferred; changed=true; }
            continue;
        }
        if (!worker_.joinable()) worker_=std::thread(&BrowserPreviewService::run,this);
        if (!retry_) ++automatic_;
        retry_=0;
        active_=card.serial;
        card.preview=State::Loading;
        const auto& s=card.stream;
        task_=Task{card.serial,s.videoUrl,s.headers,!s.hlsSourceUrl.empty()};
        wake_.notify_one();
        return true;
    }
    retry_=0;
    return changed;
}

void BrowserPreviewService::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock,[this]{return stopping_ || task_.has_value();});
        if (stopping_) return;
        auto job=std::move(*task_);
        task_.reset();
        lock.unlock();
        Deadline deadline{active_,job.serial};
        PreviewInfo info;
        auto result=extract(deadline,job.url,job.headers,job.hls,info);
        lock.lock();
        if (active_==job.serial) {
            pixels_=std::move(result);
            width_=info.width; height_=info.height;
            duration_=job.hls ? 0 : info.duration;
            ready_=true;
        }
    }
}
} // namespace FluxPlayer
#endif
