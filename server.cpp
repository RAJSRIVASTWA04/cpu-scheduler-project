#define _WIN32_WINNT 0x0601
#define CPPHTTPLIB_NO_CREATEFILE2

#include "httplib.h"
#include "json.hpp"
#include <vector>
#include <algorithm>
#include <cmath>
#include <iostream>

using json = nlohmann::json;

struct Process {
    int id, arrival, burst, remaining;
    std::string type; // interactive / background
};

struct Block {
    int id, start, end;
};

int main(){
    httplib::Server svr;

    svr.Post("/schedule", [](const httplib::Request& req, httplib::Response& res){

        json input = json::parse(req.body);
        std::string algo = input["algo"];
        int q = input["quantum"];

        double battery = input.value("battery", 60);
        std::string mode = input.value("mode", "balanced");

        // CPU speed
        double speed = 1.0;
        if(mode == "power_save") speed = 0.5;
        else if(mode == "balanced") speed = 0.75;
        else speed = 1.0;

        // Load tasks
        std::vector<Process> p;
        for(auto &t : input["tasks"]){
            Process pr;
            pr.id = t["id"];
            pr.arrival = t["arrival"];
            pr.burst = t["burst"];
            pr.remaining = pr.burst;
            pr.type = t.value("type", "background");
            p.push_back(pr);
        }

        std::sort(p.begin(), p.end(), [](auto &a, auto &b){
            return a.arrival < b.arrival;
        });

        std::vector<Block> gantt;
        int t = 0;

        auto push = [&](int id, int s, int e){
            gantt.push_back({id, s, e});
        };

        // ======================================================
        // ============= ENERGY EFFICIENT ALGORITHM =============
        // ======================================================
        if(algo == "ee"){

            int i = 0, n = p.size();
            std::vector<Process*> ready_interactive;
            std::vector<Process*> ready_background;

            while(true){

                // Load arriving tasks
                while(i < n && p[i].arrival <= t){
                    if(p[i].type == "interactive")
                        ready_interactive.push_back(&p[i]);
                    else
                        ready_background.push_back(&p[i]);
                    i++;
                }

                if(ready_interactive.empty() && ready_background.empty()){
                    if(i < n) { t = p[i].arrival; continue; }
                    break;
                }

                Process *cur;

                // Interactive → priority
                if(!ready_interactive.empty()){
                    std::sort(ready_interactive.begin(), ready_interactive.end(),
                              [](auto *a, auto *b){ return a->remaining < b->remaining; });
                    cur = ready_interactive[0];
                }
                else {
                    // Background → longer slice
                    std::sort(ready_background.begin(), ready_background.end(),
                              [](auto *a, auto *b){ return a->remaining < b->remaining; });
                    cur = ready_background[0];
                }

                int exec = (cur->type == "interactive" ? 1 : 2);
                int scaled = std::ceil(exec / speed);
                int run = std::min(cur->remaining, scaled);

                push(cur->id, t, t + run);
                cur->remaining -= run;
                t += run;

                // Add tasks that arrived during run
                while(i < n && p[i].arrival <= t){
                    if(p[i].type == "interactive")
                        ready_interactive.push_back(&p[i]);
                    else
                        ready_background.push_back(&p[i]);
                    i++;
                }

                // Remove from queue if finished
                if(cur->remaining == 0){
                    if(cur->type == "interactive")
                        ready_interactive.erase(
                            std::remove(ready_interactive.begin(), ready_interactive.end(), cur),
                            ready_interactive.end());
                    else
                        ready_background.erase(
                            std::remove(ready_background.begin(), ready_background.end(), cur),
                            ready_background.end());
                }
            }
        }

        // ======================================================
        // ============= STANDARD ALGORITHMS =====================
        // ======================================================

        else if(algo == "fcfs"){
            for(auto &x : p){
                if(t < x.arrival) t = x.arrival;
                push(x.id, t, t + x.burst);
                t += x.burst;
            }
        }

        else if(algo == "sjf"){
            std::sort(p.begin(), p.end(), [](auto &a, auto &b){
                return a.burst < b.burst;
            });

            for(auto &x : p){
                if(t < x.arrival) t = x.arrival;
                push(x.id, t, t + x.burst);
                t += x.burst;
            }
        }

        else if(algo == "srtf"){
            int i = 0, n = p.size();
            std::vector<Process*> ready;

            while(true){
                while(i < n && p[i].arrival <= t)
                    ready.push_back(&p[i++]);

                if(ready.empty()){
                    if(i < n){ t = p[i].arrival; continue; }
                    break;
                }

                std::sort(ready.begin(), ready.end(),
                          [](auto *a, auto *b){ return a->remaining < b->remaining; });

                Process *cur = ready[0];
                push(cur->id, t, t + 1);

                cur->remaining--;
                if(cur->remaining == 0)
                    ready.erase(ready.begin());

                t++;
            }
        }

        else if(algo == "rr"){
            int i = 0, n = p.size();
            std::vector<Process*> ready;

            while(true){
                while(i < n && p[i].arrival <= t)
                    ready.push_back(&p[i++]);

                if(ready.empty()){
                    if(i < n){ t = p[i].arrival; continue; }
                    break;
                }

                Process *cur = ready.front();
                ready.erase(ready.begin());

                int run = std::min(q, cur->remaining);
                push(cur->id, t, t + run);
                cur->remaining -= run;
                t += run;

                while(i < n && p[i].arrival <= t)
                    ready.push_back(&p[i++]);

                if(cur->remaining > 0)
                    ready.push_back(cur);
            }
        }

        // ======================================================
        // =============== RESULTS ==============================
        // ======================================================

        json result;
        result["algo"] = algo;

        std::vector<json> proc;
        double total_energy = 0;

        for(auto &x : p){
            int comp = 0;
            for(auto &g : gantt)
                if(g.id == x.id) comp = std::max(comp, g.end);

            int tat = comp - x.arrival;
            int wt = tat - x.burst;

            double weight = (x.type == "interactive") ? 1.2 : 0.8;
            total_energy += x.burst * speed * speed * weight;

            proc.push_back({
                {"id", x.id},
                {"arrival", x.arrival},
                {"burst", x.burst},
                {"completion", comp},
                {"waiting", wt},
                {"turnaround", tat}
            });
        }

        result["results"] = proc;

        // Averages
        double sw = 0, st = 0;
        for(auto &r : proc){
            sw += r["waiting"].get<int>();
            st += r["turnaround"].get<int>();
        }
        sw /= proc.size();
        st /= proc.size();

        result["avg_wait"] = sw;
        result["avg_turn"] = st;
        result["energy"] = total_energy;

        // Gantt output
        std::vector<json> gOut;
        for(auto &g : gantt){
            gOut.push_back({
                {"id", g.id},
                {"start", g.start},
                {"end", g.end}
            });
        }
        result["gantt"] = gOut;

        res.set_content(result.dump(), "application/json");
    });

    // CORS
    svr.set_default_headers({
        {"Access-Control-Allow-Origin", "*"},
        {"Access-Control-Allow-Methods", "POST, GET, OPTIONS"},
        {"Access-Control-Allow-Headers", "Content-Type"}
    });

    svr.Options(".*", [](const httplib::Request&, httplib::Response& res){
        res.status = 200;
    });

    std::cout << "Backend running at http://localhost:8080\n";
    svr.listen("0.0.0.0", 8080);
}
