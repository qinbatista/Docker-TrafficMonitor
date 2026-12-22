#include "httplib.h"
#include "store.hpp"
#include "month.hpp"
#include <csignal>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>

namespace traffic {
using httplib::Request;
using httplib::Response;
using Params = map<string,string>;

static void json(Response& res, int code, string body) {
    res.status = code;
    res.set_content(move(body), "application/json");
}
static Params filters(const Request& req, bool live) {
    Params p{{"scope","device"},{"interface",""},{"protocol",""},{"port",""},
             {"limit","200"},{"offset","0"}};
    if (!live) p.insert({{"bucket","total"},{"from",""},{"to",""}});
    for (auto& [k,v] : req.params) {
        check(p.contains(k) && req.get_param_value_count(k)==1 && !v.empty(), "invalid parameter");
        p[k]=v;
    }
    if (!req.has_param("scope") && (!p["port"].empty() || !p["protocol"].empty()))
        p["scope"]="port";
    bool ports=p["scope"]=="port";
    check(ports || p["scope"]=="interface" || p["scope"]=="device","invalid scope");
    check(p["interface"].empty() || valid_interface(p["interface"]),"invalid interface");
    check(p["protocol"].empty() || (ports && (p["protocol"]=="tcp" || p["protocol"]=="udp")),
          "protocol requires port scope");
    check(ports || p["port"].empty(),"port requires port scope");
    return p;
}

static string report(const Request& req, bool live) {
    auto p=filters(req,live);
    bool ports=p["scope"]=="port", device=p["scope"]=="device";
    Number limit=integer(p["limit"],1,5000), offset=integer(p["offset"],0,100000000);
    Number port=p["port"].empty() ? 0 : integer(p["port"],1,65535);
    Number proto=p["protocol"].empty()?0:(p["protocol"]=="tcp"?6:17);
    Database d(SQLITE_OPEN_READONLY);
    d.exec("PRAGMA temp_store=MEMORY; BEGIN");
    auto start=chrono::steady_clock::now();
    sqlite3_progress_handler(d.db,25000,[](void* p)->int {
        return chrono::steady_clock::now()-*static_cast<chrono::steady_clock::time_point*>(p)>chrono::seconds(4);
    },&start);
    auto s=status(d);
    string bucket=live?"second":p["bucket"];
    static const map<string,Number> steps{{"second",1},{"minute",60},{"hour",3600},{"day",86400},{"total",0}};
    check(steps.contains(bucket),"invalid bucket");
    auto step=steps.at(bucket);
    Number end=s.last+1;
    Number earliest=max(s.first,s.last-DetailWindow+1);
    Number from=live?s.last:(step==1?earliest:s.first);
    bool range=!live && (!p["from"].empty() || !p["to"].empty());
    if (range) {
        if (!p["from"].empty()) from=integer(p["from"],0,4102444800LL);
        if (!p["to"].empty()) end=integer(p["to"],1,4102444801LL);
        check(end>from,"to must be greater than from");
    }
    bool useTotals=!step && !range;
    bool useSeconds=live || step==1 || (range && from>=earliest);
    if (step==1 && !live && s.last) check(from>=earliest,"seconds outside retained window");
    string table=useTotals?"totals":useSeconds?"seconds":"minutes";
    if (table=="minutes") {
        from=from/60*60;
        end=(end+59)/60*60;
    }
    string sql="SELECT ";
    sql+=step?"(t/"+to_string(step)+")*"+to_string(step):"0";
    sql+=device?",''":",iface";
    sql+=",proto,port,SUM(rx) AS r,SUM(tx) AS w FROM "+table+" WHERE ";
    sql+=ports?"proto>0":"proto=0";
    if (!useTotals) sql+=" AND t>=?1 AND t<?2";
    if (port) sql+=" AND port=?3";
    if (proto) sql+=" AND proto=?4";
    if (!p["interface"].empty()) sql+=" AND iface=?5";
    sql+=" GROUP BY 1,2,3,4 ORDER BY 1 DESC,(SUM(rx)+SUM(tx)) DESC,2,3,4 LIMIT ?6 OFFSET ?7";
    Statement rows(d,sql);
    if (!useTotals) { rows.bind(1,from); rows.bind(2,end); }
    if (port) rows.bind(3,port);
    if (proto) rows.bind(4,proto);
    if (!p["interface"].empty()) rows.bind(5,p["interface"]);
    rows.bind(6,limit+1); rows.bind(7,offset);
    string out="{"+s.fields()+",\"scope\":\""+p["scope"]+"\",\"bucket\":\""+bucket+
        "\",\"from\":"+to_string(from)+",\"to\":"+to_string(end)+",\"rows\":[";
    int count=0;
    bool more=false;
    while (rows.next()) {
        if (count==limit) { more=true; break; }
        if (count++) out+=',';
        out+="{";
        if (step) out+="\"time\":"+to_string(rows.get(0))+",";
        if (!device) out+="\"interface\":\""+rows.text(1)+"\",";
        if (ports) {
            out+=rows.get(2)==6?"\"protocol\":\"tcp\",":"\"protocol\":\"udp\",";
            out+="\"port\":"+to_string(rows.get(3))+",";
        }
        auto rx=rows.get(4),tx=rows.get(5);
        out+="\"rx_bytes\":"+to_string(rx)+",\"tx_bytes\":"+to_string(tx)+
             ",\"total_bytes\":"+to_string(rx+tx);
        if (live && s.ms>0) {
            out+=",\"rx_bytes_per_second\":"+to_string(rx*1000.0/s.ms)+
                 ",\"tx_bytes_per_second\":"+to_string(tx*1000.0/s.ms);
        }
        out+="}";
    }
    return out+"],\"count\":"+to_string(count)+",\"next_offset\":"+
           (more?to_string(offset+count):"null")+"}";
}

static bool authorized(const Request& req, const string& expected) {
    auto value=req.get_header_value("Authorization");
    if (value.size()!=expected.size()) return false;
    unsigned int diff=0;
    for (size_t i=0;i<value.size();++i) diff|=value[i]^expected[i];
    return diff==0;
}

static int serve() {
    string secret;
    ifstream("/run/secrets/ingest")>>secret;
    if (secret.size()!=64 || secret.find_first_not_of("0123456789abcdef")!=string::npos)
        throw runtime_error("expected a 32-byte hex ingest key");
    const string bearer="Bearer "+secret;
    string read_key;
    ifstream("/run/secrets/monthly")>>read_key;
    if (!read_key.empty() && (read_key==secret || read_key.size()!=64 ||
        read_key.find_first_not_of("0123456789abcdef")!=string::npos))
        throw runtime_error("invalid monthly read key");
    const string monthly_bearer="Bearer "+read_key;
    Monthly monthly;
    Store store;
    httplib::Server server;
    server.new_task_queue=[] { return new httplib::ThreadPool(4,8,64); };
    server.set_payload_max_length(4194304);
    server.set_read_timeout(4,0);
    server.set_write_timeout(5,0);
    server.set_keep_alive_max_count(32);
    server.set_default_headers({{"Cache-Control","no-store"},{"X-Content-Type-Options","nosniff"}});
    server.set_pre_routing_handler([](const Request& req,Response& res) {
        auto host=req.get_header_value("Host");
        auto name=host.substr(0,host.find(':'));
        if ((name!="localhost" && name!="127.0.0.1" && name!="traffic-monitor" && name!="TrafficMonitor" && name!="trafficmonitor") ||
             req.has_header("Origin")) {
            json(res,403,R"({"error":"local API only"})");
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    server.set_exception_handler([](const Request&,Response& res,exception_ptr ex){
        try { rethrow_exception(ex); }
        catch (const BadInput& e) { json(res,400,string("{\"error\":\"")+e.what()+"\"}"); }
        catch (const exception& e) { cerr<<e.what()<<'\n';json(res,503,R"({"error":"storage unavailable"})"); }
    });
    server.set_error_handler([](const Request&,Response& res){
        if (res.body.empty()) json(res,res.status,R"({"error":"request rejected"})");
    });
    server.Get("/health",[](const Request&,Response& res){
        Database d(SQLITE_OPEN_READONLY);
        auto s=status(d);
        json(res,200,"{\"ok\":true,"+s.fields()+"}");
    });
    server.Get("/v1/live",[](const Request& r,Response& out){json(out,200,report(r,true));});
    server.Get("/v1/traffic",[](const Request& r,Response& out){json(out,200,report(r,false));});
    if (!read_key.empty()) server.Get("/v1/month",[&](const Request& req,Response& res){
        auto format=req.has_param("format")?req.get_param_value("format"):"json";
        bool plain=format=="text",picture=format=="png";
        auto reply=[&](int code,string body) {
            if (picture && code==200) {
                res.status=code;
                res.set_header("Content-Disposition","inline; filename=month.png");
                return res.set_content(move(body),"image/png");
            }
            if (!plain) return json(res,code,move(body));
            res.status=code;
            res.set_content(move(body),"text/plain; charset=utf-8");
        };
        auto error=[&](int code,const string& message) {
            reply(code,plain?message:"{\"error\":\""+message+"\",\"summary\":\""+message+"\"}");
        };
        if (!authorized(req,monthly_bearer)) {
            error(401,"月报验证失败，请检查快捷指令的只读密钥。");
            return;
        }
        try {
            check(plain || picture || format=="json","invalid format");
            for (auto& [k,v]:req.params)
                check((k=="limit" || k=="offset" || k=="format") && req.get_param_value_count(k)==1,"invalid parameter");
            auto limit=req.has_param("limit")?integer(req.get_param_value("limit"),1,picture?32:1000):10;
            auto offset=req.has_param("offset")?integer(req.get_param_value("offset"),0,65535):0;
            reply(200,monthly.report(limit,offset,format));
        } catch (const BadInput&) {
            error(400,"月报查询参数无效，请检查格式和分页范围。");
        } catch (const exception& e) {
            cerr<<e.what()<<'\n';
            error(503,"月报暂时无法读取，请稍后重试。");
        }
    });
    server.Post("/internal/sample",[&](const Request& req,Response& res){
        if (!authorized(req,bearer)) {json(res,401,R"({"error":"unauthorized"})");return;}
        auto frame=parse_frame(req.body);
        bool added=store.commit(frame);
        json(res,200,added?R"({"stored":true})":R"({"stored":false})");
    });
    sigset_t mask;
    sigemptyset(&mask);sigaddset(&mask,SIGINT);sigaddset(&mask,SIGTERM);
    pthread_sigmask(SIG_BLOCK,&mask,nullptr);
    if (!server.bind_to_port("0.0.0.0",8080)) return 2;
    thread shutdown([&]{int sig=0;sigwait(&mask,&sig);server.stop();});
    bool ok=server.listen_after_bind();
    pthread_kill(shutdown.native_handle(),SIGTERM);
    shutdown.join();
    return ok?0:2;
}
} // namespace traffic

int main(int argc,char** argv) {
    signal(SIGPIPE,SIG_IGN);
    if (argc==2 && std::string_view(argv[1])=="--check") {
        httplib::Client c("127.0.0.1",8080);
        c.set_read_timeout(2,0);
        auto r=c.Get("/health");
        return r && r->status==200?0:1;
    }
    try { return traffic::serve(); }
    catch (const std::exception& ex) {std::cerr<<ex.what()<<'\n';return 1;}
}
