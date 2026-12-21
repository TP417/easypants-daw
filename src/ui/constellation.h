#pragma once
namespace tgp::ui {
struct State;
void setupWindows(State&, void*);
bool confirmDiscard(State&);
void showConstellation(State& state);
void closeConstellation();
void pumpConstellation(State& state);
bool studioVisible();
bool classicVisible();
}
