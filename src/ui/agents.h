#pragma once
namespace tgp::ui {
struct State;
bool startAgents(State& s, bool developer=false);
bool agentsRunning();
bool agentsIdle(int seconds);
void pumpAgents(State& s);
void stopAgents();
}
