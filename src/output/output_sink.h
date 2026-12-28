#pragma once
// Interface d'une sortie (manette virtuelle). Submit() est appele uniquement
// depuis le thread temps reel ; il doit etre rapide et ne jamais bloquer.

#include "core/types.h"

namespace et {

class IOutputSink {
public:
    virtual ~IOutputSink() = default;
    virtual const char* Name() const = 0;
    virtual bool Submit(const RawState& s) = 0;
    // Slot XInput occupe par la manette virtuelle (-1 si inconnu) : la source
    // d'entree doit l'ignorer, sinon boucle de retour (on relirait notre sortie).
    virtual int UserIndex() const = 0;
};

}  // namespace et
