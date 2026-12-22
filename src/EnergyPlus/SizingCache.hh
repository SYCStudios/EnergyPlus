// EnergyPlus, Copyright (c) 1996-present, The Board of Trustees of the University of Illinois,
// The Regents of the University of California, through Lawrence Berkeley National Laboratory
// (subject to receipt of any required approvals from the U.S. Dept. of Energy), Oak Ridge
// National Laboratory, managed by UT-Battelle, Alliance for Energy Innovation, LLC, and other
// contributors. All rights reserved.
//
// NOTICE: This Software was developed under funding from the U.S. Department of Energy and the
// U.S. Government consequently retains certain rights. As such, the U.S. Government has been
// granted for itself and others acting on its behalf a paid-up, nonexclusive, irrevocable,
// worldwide license in the Software to reproduce, distribute copies to the public, prepare
// derivative works, and perform publicly and display publicly, and to permit others to do so.
//
// Redistribution and use in source and binary forms, with or without modification, are permitted
// provided that the following conditions are met:
//
// (1) Redistributions of source code must retain the above copyright notice, this list of
//     conditions and the following disclaimer.
//
// (2) Redistributions in binary form must reproduce the above copyright notice, this list of
//     conditions and the following disclaimer in the documentation and/or other materials
//     provided with the distribution.
//
// (3) Neither the name of the University of California, Lawrence Berkeley National Laboratory,
//     the University of Illinois, U.S. Dept. of Energy nor the names of its contributors may be
//     used to endorse or promote products derived from this software without specific prior
//     written permission.
//
// (4) Use of EnergyPlus(TM) Name. If Licensee (i) distributes the software in stand-alone form
//     without changes from the version obtained under this License, or (ii) Licensee makes a
//     reference solely to the software portion of its product, Licensee must refer to the
//     software as "EnergyPlus version X" software, where "X" is the version number Licensee
//     obtained under this License and may not use a different name for the software. Except as
//     specifically required in this Section (4), Licensee shall not use in a company name, a
//     product name, in advertising, publicity, or other promotional activities any name, trade
//     name, trademark, logo, or other designation of "EnergyPlus", "E+", "e+" or confusingly
//     similar designation, without the U.S. Department of Energy's prior written consent.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
// IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
// AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
// CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
// OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#ifndef SizingCache_hh_INCLUDED
#define SizingCache_hh_INCLUDED

// C++ Headers
#include <string>
#include <vector>

// Third Party Headers
#include <nlohmann/json.hpp>

// EnergyPlus Headers
#include <EnergyPlus/EnergyPlus.hh>
#include <EnergyPlus/FileSystem.hh>

namespace EnergyPlus {

struct EnergyPlusData;

// Saves the results of the zone sizing simulations, so that another run of a model whose sizing inputs have not changed
// (for example with a different run period or other outputs) can skip them.
//
// This is only active if there is a folder named "sizing_cache" next to the EnergyPlus program. Deleting the folder turns
// it off, and deleting the files in it is always safe.
namespace SizingCache {

    // Text for each input object that can affect zone sizing, in an order that does not depend on the order in the input.
    // Names that programs generate anew each time they write a model (UUIDs in braces) are replaced by labels that depend
    // only on how the name is used, so that writing the same model twice gives the same text.
    std::vector<std::string> canonicalInput(nlohmann::json const &epJSON);

    class ZoneSizingCache
    {
    public:
        // Must be constructed after SetupZoneSizing
        explicit ZoneSizingCache(EnergyPlusData &state);

        // Replaces the zone sizing simulations. Returns false, having changed nothing, if there are no saved results.
        bool restore(EnergyPlusData &state, int &lastMonth, int &lastDayOfMonth) const;

        // To be called between the zone sizing simulations and UpdateZoneSizing(EndZoneSizingCalc)
        void save(EnergyPlusData &state, int lastMonth, int lastDayOfMonth) const;

        bool active() const
        {
            return !this->filePath.empty();
        }

    private:
        fs::path filePath; // Empty if saved results cannot be used for this model
        int numMessages = 0;
    };

} // namespace SizingCache

} // namespace EnergyPlus

#endif
