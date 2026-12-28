#include "output/vigem_x360_sink.h"

#include <windows.h>

#include <ViGEm/Client.h>

#include <cstdio>

namespace et {

namespace {
PVIGEM_CLIENT C(void* p) { return static_cast<PVIGEM_CLIENT>(p); }
PVIGEM_TARGET T(void* p) { return static_cast<PVIGEM_TARGET>(p); }

void CALLBACK NotifyThunk(PVIGEM_CLIENT, PVIGEM_TARGET, UCHAR large, UCHAR small, UCHAR, LPVOID user) {
    if (auto* self = static_cast<ViGEmX360Sink*>(user)) self->OnRumble(large, small);
}
}  // namespace

std::unique_ptr<ViGEmX360Sink> ViGEmX360Sink::Create(RumbleFn onRumble, std::string& err) {
    std::unique_ptr<ViGEmX360Sink> s(new ViGEmX360Sink());
    s->onRumble_ = std::move(onRumble);

    s->client_ = vigem_alloc();
    if (!s->client_) {
        err = "vigem_alloc a échoué (mémoire)";
        return nullptr;
    }
    VIGEM_ERROR e = vigem_connect(C(s->client_));
    if (!VIGEM_SUCCESS(e)) {
        char b[96];
        if (e == VIGEM_ERROR_BUS_NOT_FOUND)
            std::snprintf(b, sizeof(b), "ViGEmBus n'est pas installé");
        else
            std::snprintf(b, sizeof(b), "Connexion à ViGEmBus impossible (0x%08X)", static_cast<unsigned>(e));
        err = b;
        return nullptr;
    }
    s->connected_ = true;

    // Juste apres l'installation de ViGEmBus, Windows installe le pilote Xbox 360 au premier
    // branchement virtuel : la manette n'est pas « prete » a temps et ViGEm la retire
    // (0xE0000007). On reessaie avec une cible neuve, jusqu'a 4 fois sur ~6 s.
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (attempt > 0) Sleep(1500);
        s->target_ = vigem_target_x360_alloc();
        if (!s->target_) {
            err = "vigem_target_x360_alloc a échoué";
            return nullptr;
        }
        e = vigem_target_add(C(s->client_), T(s->target_));
        if (VIGEM_SUCCESS(e)) break;
        vigem_target_free(T(s->target_));
        s->target_ = nullptr;
        if (e != VIGEM_ERROR_TARGET_NOT_PLUGGED_IN && e != VIGEM_ERROR_NO_FREE_SLOT) break;
    }
    if (!VIGEM_SUCCESS(e)) {
        char b[320];
        if (e == VIGEM_ERROR_TARGET_NOT_PLUGGED_IN)
            std::snprintf(b, sizeof(b),
                          "Windows n'a pas pu démarrer la manette virtuelle (0x%08X). Réessayez dans quelques "
                          "secondes ; si l'erreur persiste, redémarrez le PC (pilote Xbox 360 à finir d'installer)",
                          static_cast<unsigned>(e));
        else if (e == VIGEM_ERROR_NO_FREE_SLOT)
            std::snprintf(b, sizeof(b), "Plus de place pour une manette virtuelle (0x%08X) : fermez les autres "
                          "logiciels qui en créent (DS4Windows, Steam Input…)", static_cast<unsigned>(e));
        else
            std::snprintf(b, sizeof(b), "Création de la manette virtuelle impossible (0x%08X)", static_cast<unsigned>(e));
        err = b;
        return nullptr;
    }
    s->added_ = true;

    // L'index XInput est attribue de facon asynchrone par Windows.
    for (int i = 0; i < 100; ++i) {
        ULONG idx = 0;
        if (VIGEM_SUCCESS(vigem_target_x360_get_user_index(C(s->client_), T(s->target_), &idx))) {
            s->userIndex_ = static_cast<int>(idx);
            break;
        }
        Sleep(10);
    }

    if (s->onRumble_) {
        e = vigem_target_x360_register_notification(C(s->client_), T(s->target_), &NotifyThunk, s.get());
        s->notify_ = VIGEM_SUCCESS(e);
    }
    return s;
}

ViGEmX360Sink::~ViGEmX360Sink() {
    if (target_) {
        if (notify_) vigem_target_x360_unregister_notification(T(target_));
        if (added_) vigem_target_remove(C(client_), T(target_));
        vigem_target_free(T(target_));
    }
    if (client_) {
        if (connected_) vigem_disconnect(C(client_));
        vigem_free(C(client_));
    }
}

bool ViGEmX360Sink::Submit(const RawState& s) {
    XUSB_REPORT r{};
    r.wButtons = s.buttons;
    r.bLeftTrigger = s.lt;
    r.bRightTrigger = s.rt;
    r.sThumbLX = s.lx;
    r.sThumbLY = s.ly;
    r.sThumbRX = s.rx;
    r.sThumbRY = s.ry;
    return VIGEM_SUCCESS(vigem_target_x360_update(C(client_), T(target_), r));
}

}  // namespace et
