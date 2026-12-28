#pragma once
// Orchestration de la sortie virtuelle, sur un thread de travail dedie
// (les appels HidHideCLI prennent des centaines de ms : jamais sur l'UI ni
// sur le thread temps reel).
//
// Activation   : manette virtuelle -> exclusion de son slot -> branchement
//                dans le thread temps reel -> masquage HidHide (option).
// Desactivation (bypass) : restauration HidHide -> debranchement -> suppression
//                de la manette virtuelle. Les jeux retrouvent la manette native.

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "device/xinput_source.h"
#include "runtime/poller.h"

namespace et {

class ViGEmX360Sink;

enum class OutputState { Off, Starting, Active, Stopping, Error };
const char* OutputStateName(OutputState s);

struct OutputStatus {
    OutputState state = OutputState::Off;
    bool vigemInstalled = false;
    bool hidhideInstalled = false;
    std::string hidhidePath;
    bool elevated = false;
    bool needsElevation = false;   // HidHide a refuse faute de droits admin
    bool cloakRequested = true;
    bool cloakActive = false;      // masquage applique par nous
    int virtualSlot = -1;
    std::vector<std::string> hiddenByUs;
    // Sonde : ce que voit un processus non autorise (= un jeu).
    bool probeValid = false;
    std::vector<SlotProbe> probe;
    bool eliteVisibleToGames = false;
    bool virtualVisibleToGames = false;
    int otherVisibleToGames = 0;  // autres manettes vues par la sonde (ni Elite, ni notre virtuelle)
    std::string message;           // derniere info / erreur lisible
    bool messageIsError = false;
};

class OutputController {
public:
    explicit OutputController(Poller& poller);
    ~OutputController();  // desactive et restaure de facon synchrone

    void RequestEnable(bool cloak);
    void RequestDisable();          // = bypass / arret d'urgence
    void RequestRestoreHidHide();   // restaure un etat residuel
    OutputStatus Status() const;
    bool IsActiveOrStarting() const;

private:
    enum class Cmd { Enable, Disable, Restore };
    void Run(std::stop_token st);
    void DoDetect();
    void DoEnable(bool cloak);
    void DoDisable();
    void DoRestoreResidual(const char* reason);
    void DoProbe();
    void Update(const std::function<void(OutputStatus&)>& fn);
    void Message(const std::string& m, bool error);

    Poller& poller_;
    std::unique_ptr<ViGEmX360Sink> sink_;
    bool cloakApplied_ = false;

    mutable std::mutex m_;
    std::condition_variable_any cv_;
    std::deque<std::pair<Cmd, bool>> queue_;
    bool idle_ = true;
    OutputStatus status_;
    std::jthread thread_;  // dernier membre
};

}  // namespace et
