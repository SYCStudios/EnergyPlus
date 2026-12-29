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

// C++ Headers
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>

// EnergyPlus Headers
#include <EnergyPlus/Data/EnergyPlusData.hh>
#include <EnergyPlus/DataEnvironment.hh>
#include <EnergyPlus/DataErrorTracking.hh>
#include <EnergyPlus/DataGlobals.hh>
#include <EnergyPlus/DataHVACGlobals.hh>
#include <EnergyPlus/DataHeatBalFanSys.hh>
#include <EnergyPlus/DataHeatBalance.hh>
#include <EnergyPlus/DataLoopNode.hh>
#include <EnergyPlus/DataSizing.hh>
#include <EnergyPlus/DataStringGlobals.hh>
#include <EnergyPlus/DataSystemVariables.hh>
#include <EnergyPlus/DataZoneEnergyDemands.hh>
#include <EnergyPlus/DataZoneEquipment.hh>
#include <EnergyPlus/DisplayRoutines.hh>
#include <EnergyPlus/IOFiles.hh>
#include <EnergyPlus/InputProcessing/InputProcessor.hh>
#include <EnergyPlus/PluginManager.hh>
#include <EnergyPlus/SizingCache.hh>
#include <EnergyPlus/UtilityRoutines.hh>
#include <EnergyPlus/WeatherManager.hh>
#include <EnergyPlus/ZoneTempPredictorCorrector.hh>

namespace EnergyPlus::SizingCache {

namespace {

    using json = nlohmann::json;

    constexpr std::string_view formatVersion = "EnergyPlus zone sizing 2\n"; // Change when the file contents change
    constexpr std::uintmax_t maxFolderBytes = 500u * 1024u * 1024u;          // Oldest files are deleted above this size
    constexpr std::size_t uuidLength = 38;                                   // Including the braces

    std::uint64_t hash(std::string_view const text, std::uint64_t h = 14695981039346656037ull) // FNV-1a
    {
        for (char const c : text) {
            h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        }
        return h;
    }

    bool isUuid(std::string_view const text, std::size_t const pos)
    {
        if (text[pos] != '{' || pos + uuidLength > text.size() || text[pos + uuidLength - 1] != '}') {
            return false;
        }
        for (std::size_t i = 1; i + 1 < uuidLength; ++i) {
            char const c = text[pos + i];
            bool const dash = i == 9 || i == 14 || i == 19 || i == 24;
            if (dash ? c != '-' : std::isxdigit(static_cast<unsigned char>(c)) == 0) {
                return false;
            }
        }
        return true;
    }

    std::vector<std::size_t> findUuids(std::string_view const text)
    {
        std::vector<std::size_t> positions;
        for (std::size_t pos = text.find('{'); pos != std::string_view::npos; pos = text.find('{', pos + 1)) {
            if (isUuid(text, pos)) {
                positions.push_back(pos);
            }
        }
        return positions;
    }

    template <typename Replace> std::string replaceUuids(std::string const &text, std::vector<std::size_t> const &positions, Replace const &replace)
    {
        std::string result;
        std::size_t last = 0;
        for (std::size_t const pos : positions) {
            result.append(text, last, pos - last);
            result += replace(text.substr(pos, uuidLength));
            last = pos + uuidLength;
        }
        return result.append(text, last, std::string::npos);
    }

    bool affectsZoneSizing(std::string_view const objectType)
    {
        if (objectType == "Output:Diagnostics") { // Includes options that change how shading is calculated
            return true;
        }
        return !objectType.starts_with("Output:") && !objectType.starts_with("OutputControl:") && !objectType.starts_with("LifeCycleCost:");
    }

    // The dates of a run period do not matter for zone sizing. That there is one does: the location then comes from the weather file.
    constexpr std::array<std::string_view, 7> runPeriodDates{
        "begin_month", "begin_day_of_month", "begin_year", "end_month", "end_day_of_month", "end_year", "day_of_week_for_start_day"};

    // Binary files with the same sequence of values for reading and writing
    class Writer
    {
    public:
        template <typename... Ts> void operator()(Ts const &...values)
        {
            (this->put(values), ...);
        }
        std::string bytes;

    private:
        template <typename T> void raw(T const &value)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            this->bytes.append(reinterpret_cast<char const *>(&value), sizeof(T));
        }
        template <typename T>
            requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
        void put(T const &value)
        {
            this->raw(value);
        }
        void put(std::string const &value)
        {
            this->raw(static_cast<std::uint32_t>(value.size()));
            this->bytes += value;
        }
        template <typename T>
            requires requires(T const &array) { array.allocated(); }
        void put(T const &array)
        {
            // Many of the sequences are constant, and stored as one value
            auto const n = static_cast<std::uint32_t>(array.size());
            bool constant = n > 0;
            for (std::uint32_t i = 1; i < n && constant; ++i) {
                constant = std::memcmp(&array[i], &array[0], sizeof(Real64)) == 0;
            }
            this->raw(n);
            this->raw(constant);
            for (std::uint32_t i = 0; i < (constant ? 1u : n); ++i) {
                this->raw(array[i]);
            }
        }
    };

    class Reader
    {
    public:
        explicit Reader(std::string_view const t_bytes) : bytes(t_bytes)
        {
        }
        template <typename... Ts> void operator()(Ts &...values)
        {
            (this->get(values), ...);
        }
        bool complete() const // Everything was read, and nothing was missing
        {
            return this->ok && this->bytes.empty();
        }
        bool good() const
        {
            return this->ok;
        }

    private:
        template <typename T> void raw(T &value)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            if (this->ok && this->bytes.size() >= sizeof(T)) {
                std::memcpy(&value, this->bytes.data(), sizeof(T));
                this->bytes.remove_prefix(sizeof(T));
            } else {
                this->ok = false;
            }
        }
        template <typename T>
            requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
        void get(T &value)
        {
            this->raw(value);
        }
        void get(std::string &value)
        {
            std::uint32_t n = 0;
            this->raw(n);
            if (!this->ok || this->bytes.size() < n) {
                this->ok = false;
                return;
            }
            value = this->bytes.substr(0, n);
            this->bytes.remove_prefix(n);
        }
        template <typename T>
            requires requires(T &array) { array.allocated(); }
        void get(T &array)
        {
            std::uint32_t n = 0;
            bool constant = false;
            this->raw(n);
            this->raw(constant);
            if (!this->ok || this->bytes.size() < (constant ? 1u : std::size_t(n)) * sizeof(Real64)) {
                this->ok = false;
                return;
            }
            if (array.size() != n) {
                array.allocate(static_cast<int>(n));
            }
            for (std::uint32_t i = 0; i < n; ++i) {
                if (constant && i > 0) {
                    array[i] = array[0];
                } else {
                    this->raw(array[i]);
                }
            }
        }
        std::string_view bytes;
        bool ok = true;
    };

    // All members except names, object indexes and pointers, which are set from the input before zone sizing starts
    template <typename Archive, typename Data> void zoneSizing(Archive &archive, Data &z)
    {
        archive(z.CoolDesTemp,
                z.HeatDesTemp,
                z.CoolDesHumRat,
                z.HeatDesHumRat,
                z.DesOAFlowPPer,
                z.DesOAFlowPerArea,
                z.DesCoolMinAirFlow,
                z.DesCoolMinAirFlowFrac,
                z.DesHeatMaxAirFlow,
                z.DesHeatMaxAirFlowFrac,
                z.DesHeatMassFlow,
                z.DesHeatMassFlowNoOA,
                z.DesHeatOAFlowFrac,
                z.DesCoolMassFlow,
                z.DesCoolMassFlowNoOA,
                z.DesHeatLoad,
                z.NonAirSysDesHeatLoad,
                z.DesCoolLoad,
                z.NonAirSysDesCoolLoad,
                z.DesHeatVolFlow,
                z.DesHeatVolFlowNoOA,
                z.NonAirSysDesHeatVolFlow,
                z.DesCoolVolFlow,
                z.DesCoolVolFlowNoOA,
                z.NonAirSysDesCoolVolFlow,
                z.DesHeatVolFlowMax,
                z.DesCoolVolFlowMin,
                z.DesHeatCoilInTempTU,
                z.DesCoolCoilInTempTU,
                z.DesHeatCoilInHumRatTU,
                z.DesCoolCoilInHumRatTU,
                z.ZoneTempAtHeatPeak,
                z.ZoneRetTempAtHeatPeak,
                z.ZoneTempAtCoolPeak,
                z.ZoneRetTempAtCoolPeak,
                z.ZoneHumRatAtHeatPeak,
                z.ZoneHumRatAtCoolPeak,
                z.TimeStepNumAtHeatMax,
                z.TimeStepNumAtCoolMax,
                z.HeatDDNum);
        archive(z.CoolDDNum,
                z.MinOA,
                z.DesCoolMinAirFlow2,
                z.DesHeatMaxAirFlow2,
                z.HeatFlowSeq,
                z.HeatFlowSeqNoOA,
                z.CoolFlowSeq,
                z.CoolFlowSeqNoOA,
                z.HeatZoneTempSeq,
                z.HeatZoneRetTempSeq,
                z.CoolZoneTempSeq,
                z.CoolZoneRetTempSeq,
                z.ZoneADEffCooling,
                z.ZoneADEffHeating,
                z.ZoneSecondaryRecirculation,
                z.ZoneVentilationEff,
                z.ZonePrimaryAirFraction,
                z.ZonePrimaryAirFractionHtg,
                z.ZoneOAFracCooling,
                z.ZoneOAFracHeating,
                z.TotalOAFromPeople,
                z.TotalOAFromArea,
                z.TotPeopleInZone,
                z.TotalZoneFloorArea,
                z.SupplyAirAdjustFactor,
                z.ZpzClgByZone,
                z.ZpzHtgByZone,
                z.VozClgByZone,
                z.VozHtgByZone,
                z.VpzMinByZoneSPSized,
                z.ZoneSizThermSetPtHi,
                z.ZoneSizThermSetPtLo,
                z.CoolDesDay,
                z.HeatDesDay,
                z.ZnCoolDgnSAMethod,
                z.ZnHeatDgnSAMethod,
                z.CoolDesTempDiff,
                z.HeatDesTempDiff,
                z.CoolAirDesMethod,
                z.InpDesCoolAirFlow);
        archive(z.DesCoolMinAirFlowPerArea,
                z.HeatAirDesMethod,
                z.InpDesHeatAirFlow,
                z.DesHeatMaxAirFlowPerArea,
                z.HeatSizingFactor,
                z.CoolSizingFactor,
                z.AccountForDOAS,
                z.DOASControlStrategy,
                z.DOASLowSetpoint,
                z.DOASHighSetpoint,
                z.spaceConcurrence,
                z.EMSOverrideDesHeatMassOn,
                z.EMSValueDesHeatMassFlow,
                z.EMSOverrideDesCoolMassOn,
                z.EMSValueDesCoolMassFlow,
                z.EMSOverrideDesHeatLoadOn,
                z.EMSValueDesHeatLoad,
                z.EMSOverrideDesCoolLoadOn,
                z.EMSValueDesCoolLoad,
                z.DesHeatDens,
                z.DesCoolDens,
                z.EMSOverrideDesHeatVolOn,
                z.EMSValueDesHeatVolFlow,
                z.EMSOverrideDesCoolVolOn,
                z.EMSValueDesCoolVolFlow,
                z.DesHeatCoilInTemp,
                z.DesCoolCoilInTemp,
                z.DesHeatCoilInHumRat,
                z.DesCoolCoilInHumRat,
                z.HeatMassFlow,
                z.CoolMassFlow,
                z.HeatLoad,
                z.CoolLoad,
                z.HeatZoneTemp,
                z.HeatOutTemp,
                z.HeatMCPI,
                z.HeatMCPV,
                z.HeatZoneRetTemp,
                z.HeatTstatTemp,
                z.CoolZoneTemp);
        archive(z.CoolOutTemp,
                z.CoolZoneRetTemp,
                z.CoolTstatTemp,
                z.HeatZoneHumRat,
                z.CoolZoneHumRat,
                z.HeatOutHumRat,
                z.CoolOutHumRat,
                z.OutTempAtHeatPeak,
                z.MCPIAtHeatPeak,
                z.MCPVAtHeatPeak,
                z.OutTempAtCoolPeak,
                z.OutHumRatAtHeatPeak,
                z.OutHumRatAtCoolPeak,
                z.cHeatDDDate,
                z.cCoolDDDate,
                z.HeatLoadSeq,
                z.CoolLoadSeq,
                z.HeatOutTempSeq,
                z.HeatMCPISeq,
                z.HeatMCPVSeq,
                z.HeatTstatTempSeq,
                z.DesHeatSetPtSeq,
                z.CoolOutTempSeq,
                z.CoolTstatTempSeq,
                z.DesCoolSetPtSeq,
                z.HeatZoneHumRatSeq,
                z.CoolZoneHumRatSeq,
                z.HeatOutHumRatSeq,
                z.CoolOutHumRatSeq,
                z.ZonePeakOccupancy,
                z.DOASHeatLoad,
                z.DOASCoolLoad,
                z.DOASHeatAdd,
                z.DOASLatAdd,
                z.DOASSupMassFlow,
                z.DOASSupTemp,
                z.DOASSupHumRat,
                z.DOASTotCoolLoad,
                z.DOASHeatLoadSeq,
                z.DOASCoolLoadSeq);
        archive(z.DOASHeatAddSeq,
                z.DOASLatAddSeq,
                z.DOASSupMassFlowSeq,
                z.DOASSupTempSeq,
                z.DOASSupHumRatSeq,
                z.DOASTotCoolLoadSeq,
                z.HeatLoadNoDOAS,
                z.CoolLoadNoDOAS,
                z.DesHeatLoadNoDOAS,
                z.DesCoolLoadNoDOAS,
                z.HeatLatentLoad,
                z.CoolLatentLoad,
                z.HeatLatentLoadNoDOAS,
                z.CoolLatentLoadNoDOAS,
                z.ZoneHeatLatentMassFlow,
                z.ZoneCoolLatentMassFlow,
                z.DesLatentHeatLoad,
                z.DesLatentCoolLoad,
                z.DesLatentHeatLoadNoDOAS,
                z.DesLatentCoolLoadNoDOAS,
                z.DesLatentHeatMassFlow,
                z.DesLatentCoolMassFlow,
                z.DesLatentHeatVolFlow,
                z.DesLatentCoolVolFlow,
                z.ZoneTempAtLatentCoolPeak,
                z.OutTempAtLatentCoolPeak,
                z.ZoneHumRatAtLatentCoolPeak,
                z.OutHumRatAtLatentCoolPeak,
                z.ZoneTempAtLatentHeatPeak,
                z.OutTempAtLatentHeatPeak,
                z.ZoneHumRatAtLatentHeatPeak,
                z.OutHumRatAtLatentHeatPeak,
                z.DesLatentHeatCoilInTemp,
                z.DesLatentCoolCoilInTemp,
                z.DesLatentHeatCoilInHumRat,
                z.DesLatentCoolCoilInHumRat,
                z.TimeStepNumAtLatentHeatMax,
                z.TimeStepNumAtLatentCoolMax);
        archive(z.TimeStepNumAtLatentHeatNoDOASMax,
                z.TimeStepNumAtLatentCoolNoDOASMax,
                z.LatentHeatDDNum,
                z.LatentCoolDDNum,
                z.LatentHeatNoDOASDDNum,
                z.LatentCoolNoDOASDDNum,
                z.cLatentHeatDDDate,
                z.cLatentCoolDDDate,
                z.TimeStepNumAtHeatNoDOASMax,
                z.TimeStepNumAtCoolNoDOASMax,
                z.HeatNoDOASDDNum,
                z.CoolNoDOASDDNum,
                z.HeatLoadNoDOASSeq,
                z.CoolLoadNoDOASSeq,
                z.LatentHeatLoadSeq,
                z.LatentCoolLoadSeq,
                z.HeatLatentLoadNoDOASSeq,
                z.CoolLatentLoadNoDOASSeq,
                z.LatentCoolFlowSeq,
                z.LatentHeatFlowSeq,
                z.zoneLatentSizing,
                z.LatentCoolDesHumRat,
                z.CoolDesHumRatDiff,
                z.LatentHeatDesHumRat,
                z.HeatDesHumRatDiff,
                z.ZnLatCoolDgnSAMethod,
                z.ZnLatHeatDgnSAMethod,
                z.ZoneRetTempAtLatentCoolPeak,
                z.ZoneRetTempAtLatentHeatPeak,
                z.CoolNoDOASDesDay,
                z.HeatNoDOASDesDay,
                z.LatCoolDesDay,
                z.LatHeatDesDay,
                z.LatCoolNoDOASDesDay,
                z.LatHeatNoDOASDesDay,
                z.zoneSizingMethod);
        archive(z.CoolSizingType,
                z.HeatSizingType,
                z.CoolPeakDateHrMin,
                z.HeatPeakDateHrMin,
                z.LatCoolPeakDateHrMin,
                z.LatHeatPeakDateHrMin,
                z.heatCoilSizingMethod,
                z.maxHeatCoilToCoolingLoadSizingRatio);
    }

    template <typename Archive, typename Data> void facilitySizing(Archive &archive, Data &f)
    {
        archive(f.CoolDDNum,
                f.HeatDDNum,
                f.TimeStepNumAtCoolMax,
                f.DOASHeatAddSeq,
                f.DOASLatAddSeq,
                f.CoolOutHumRatSeq,
                f.CoolOutTempSeq,
                f.CoolZoneTempSeq,
                f.CoolLoadSeq,
                f.DesCoolLoad,
                f.TimeStepNumAtHeatMax,
                f.HeatOutHumRatSeq,
                f.HeatOutTempSeq,
                f.HeatZoneTempSeq,
                f.HeatLoadSeq,
                f.DesHeatLoad);
    }

    template <typename Archive, typename Data> void designDayWeather(Archive &archive, Data &w)
    {
        archive(w.DateString, w.Temp, w.HumRat, w.Press);
    }

    // Conditions at the end of the zone sizing simulations. The zone equipment is called once more with these, before the
    // simulation starts, which does not affect results but can give messages that quote them. The average occupancy in
    // the reports includes the sizing periods.
    template <typename Visit> void visitZoneConditions(EnergyPlusData &state, int const zoneNum, Visit const &visit)
    {
        auto &report = state.dataHeatBal->ZonePreDefRep(zoneNum);
        visit(report.NumOccAccum);
        visit(report.NumOccAccumTime);

        auto &energyDemand = state.dataZoneEnergyDemand->ZoneSysEnergyDemand(zoneNum);
        visit(energyDemand.TotalOutputRequired);
        visit(energyDemand.OutputRequiredToHeatingSP);
        visit(energyDemand.OutputRequiredToCoolingSP);
        visit(energyDemand.SupplyAirAdjustFactor);
        auto &moistureDemand = state.dataZoneEnergyDemand->ZoneSysMoistureDemand(zoneNum);
        visit(moistureDemand.TotalOutputRequired);
        visit(moistureDemand.OutputRequiredToHumidifyingSP);
        visit(moistureDemand.OutputRequiredToDehumidifyingSP);
        visit(moistureDemand.SupplyAirAdjustFactor);

        auto &heatBalance = state.dataZoneTempPredictorCorrector->zoneHeatBalance(zoneNum);
        visit(heatBalance.MAT);
        visit(heatBalance.ZT);
        visit(heatBalance.airHumRat);

        auto const visitNode = [&state, &visit](int const nodeNum) {
            if (nodeNum > 0) {
                auto &node = state.dataLoopNodes->Node(nodeNum);
                visit(node.Temp);
                visit(node.HumRat);
                visit(node.Enthalpy);
                visit(node.Press);
                visit(node.MassFlowRate);
            }
        };
        auto const &equipment = state.dataZoneEquip->ZoneEquipConfig(zoneNum);
        if (equipment.IsControlled) {
            visitNode(equipment.ZoneNode);
            for (int i = 1; i <= equipment.NumInletNodes; ++i) {
                visitNode(equipment.InletNode(i));
            }
            for (int i = 1; i <= equipment.NumExhaustNodes; ++i) {
                visitNode(equipment.ExhaustNode(i));
            }
        }
    }

    template <typename Archive, typename Data> void systemTimeStep(Archive &archive, Data &s_hvac)
    {
        archive(s_hvac.TimeStepSys, s_hvac.TimeStepSysSec, s_hvac.SysTimeElapsed, s_hvac.FracTimeStepZone);
    }

    std::string readFile(fs::path const &path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    // Identifies this build of the program, as another one could give other results
    std::string programStamp(fs::path const &folder)
    {
        std::string stamp;
        std::error_code ec;
        for (auto const &entry : fs::directory_iterator(folder, ec)) {
            std::string const name = entry.path().filename().string();
            if (entry.is_regular_file(ec) && (name.starts_with("energyplus") || name.starts_with("libenergyplusapi")) &&
                entry.path().extension() != ".pdb") {
                stamp += std::format("{} {} {}\n", name, entry.file_size(ec), entry.last_write_time(ec).time_since_epoch().count());
            }
        }
        return stamp;
    }

    int countMessages(EnergyPlusData const &state)
    {
        auto const &tracking = state.dataErrTracking;
        int count = tracking->TotalWarningErrors + tracking->TotalSevereErrors + tracking->NumRecurringErrors;
        for (auto const &recurring : tracking->RecurringErrors) {
            count += recurring.Count + recurring.WarmupCount + recurring.SizingCount;
        }
        return count;
    }

    // Object types that have been tested to give the same results with and without the zone sizing simulations. Others can
    // carry something over from those simulations: daylighting controls and equivalent layer windows are known to.
    constexpr std::array<std::string_view, 88> supportedObjects{"Branch",
                                                                "BranchList",
                                                                "Building",
                                                                "BuildingSurface:Detailed",
                                                                "Connector:Mixer",
                                                                "Connector:Splitter",
                                                                "ConnectorList",
                                                                "Construction",
                                                                "Construction:AirBoundary",
                                                                "DesignSpecification:OutdoorAir",
                                                                "ElectricEquipment",
                                                                "Exterior:Lights",
                                                                "FenestrationSurface:Detailed",
                                                                "GasEquipment",
                                                                "GlobalGeometryRules",
                                                                "InternalMass",
                                                                "LifeCycleCost:NonrecurringCost",
                                                                "LifeCycleCost:Parameters",
                                                                "LifeCycleCost:UsePriceEscalation",
                                                                "Lights",
                                                                "Material",
                                                                "Material:NoMass",
                                                                "Material:RoofVegetation",
                                                                "NodeList",
                                                                "OtherEquipment",
                                                                "OutdoorAir:Node",
                                                                "Output:Diagnostics",
                                                                "Output:Meter",
                                                                "Output:SQLite",
                                                                "Output:Table:SummaryReports",
                                                                "Output:Variable",
                                                                "Output:VariableDictionary",
                                                                "OutputControl:ReportingTolerances",
                                                                "OutputControl:Table:Style",
                                                                "People",
                                                                "Pipe:Adiabatic",
                                                                "PlantEquipmentList",
                                                                "PlantEquipmentOperation:HeatingLoad",
                                                                "PlantEquipmentOperationSchemes",
                                                                "PlantLoop",
                                                                "Pump:ConstantSpeed",
                                                                "RunPeriod",
                                                                "RunPeriodControl:DaylightSavingTime",
                                                                "RunPeriodControl:SpecialDays",
                                                                "Schedule:Compact",
                                                                "Schedule:Constant",
                                                                "Schedule:Day:Interval",
                                                                "Schedule:Week:Daily",
                                                                "Schedule:Year",
                                                                "ScheduleTypeLimits",
                                                                "SetpointManager:Scheduled",
                                                                "Shading:Building:Detailed",
                                                                "Shading:Site:Detailed",
                                                                "Shading:Zone:Detailed",
                                                                "ShadingProperty:Reflectance",
                                                                "ShadowCalculation",
                                                                "SimulationControl",
                                                                "Site:GroundTemperature:BuildingSurface",
                                                                "Site:Location",
                                                                "Site:WaterMainsTemperature",
                                                                "Sizing:Parameters",
                                                                "Sizing:Plant",
                                                                "Sizing:Zone",
                                                                "SizingPeriod:DesignDay",
                                                                "Space",
                                                                "SpaceList",
                                                                "ThermostatSetpoint:DualSetpoint",
                                                                "Timestep",
                                                                "Version",
                                                                "WaterHeater:Mixed",
                                                                "WaterHeater:Sizing",
                                                                "WaterUse:Connections",
                                                                "WaterUse:Equipment",
                                                                "WindowMaterial:Blind",
                                                                "WindowMaterial:Gas",
                                                                "WindowMaterial:Glazing",
                                                                "WindowMaterial:Shade",
                                                                "WindowMaterial:SimpleGlazingSystem",
                                                                "WindowProperty:FrameAndDivider",
                                                                "WindowShadingControl",
                                                                "Zone",
                                                                "ZoneControl:Humidistat",
                                                                "ZoneControl:Thermostat",
                                                                "ZoneHVAC:EquipmentConnections",
                                                                "ZoneHVAC:EquipmentList",
                                                                "ZoneHVAC:IdealLoadsAirSystem",
                                                                "ZoneInfiltration:DesignFlowRate",
                                                                "ZoneVentilation:WindandStackOpenArea"};

    // Models with inputs that the key does not cover, or where the zone sizing simulations produce more than is saved
    bool isSupported(EnergyPlusData &state)
    {
        for (auto const &[objectType, objects] : state.dataInputProcessing->inputProcessor->epJSON.items()) {
            // Looking for objects of a type adds an empty entry
            if (!objects.empty() && std::find(supportedObjects.begin(), supportedObjects.end(), objectType) == supportedObjects.end()) {
                return false;
            }
        }
        return state.dataGlobal->DoZoneSizing && !state.dataGlobal->CompLoadReportIsReq && !state.dataGlobal->DoPureLoadCalc &&
               !state.dataHeatBal->doSpaceHeatBalanceSizing && !state.dataGlobal->AnyEnergyManagementSystemInModel &&
               !state.dataGlobal->eplusRunningViaAPI && state.dataPluginManager->plugins.empty() && state.dataSize->NumSysSizInput == 0;
    }

} // namespace

std::vector<std::string> canonicalInput(json const &epJSON)
{
    std::vector<std::string> texts;
    auto const surfaces = epJSON.find("BuildingSurface:Detailed");
    for (auto const &[objectType, objects] : epJSON.items()) {
        if (!affectsZoneSizing(objectType)) {
            continue;
        }
        for (auto const &[name, object] : objects.items()) {
            json fields = object;
            fields.erase("idf_order");
            fields.erase("idf_max_fields");
            fields.erase("idf_max_extensible_fields");
            if (objectType == "RunPeriod" || objectType == "RunPeriod:CustomRange") {
                for (std::string_view const date : runPeriodDates) {
                    fields.erase(std::string(date));
                }
                std::string const text = "RunPeriod\n\n" + fields.dump();
                if (std::find(texts.begin(), texts.end(), text) == texts.end()) { // Several that only differ in dates count once
                    texts.push_back(text);
                }
                continue;
            }
            if (objectType == "Shading:Zone:Detailed" && surfaces != epJSON.end()) {
                // OpenStudio attaches a shade to any one of the surfaces of the zone. Only the zone matters.
                auto const baseSurface = surfaces->find(fields.value("base_surface_name", ""));
                if (baseSurface != surfaces->end()) {
                    fields["base_surface_name"] = "zone " + baseSurface->value("zone_name", "");
                }
            }
            if (objectType == "SpaceList" || objectType == "ZoneList") {
                for (auto &field : fields) {
                    if (field.is_array()) {
                        std::sort(field.begin(), field.end());
                    }
                }
            }
            // Objects without a name are numbered in input order
            bool const numbered =
                name.starts_with(objectType + ' ') && name.find_first_not_of("0123456789", objectType.size() + 1) == std::string::npos;
            texts.push_back(objectType + '\n' + (numbered ? "" : name) + '\n' + fields.dump());
        }
    }

    // Label each UUID by the objects it appears in, then refine the labels with those of the other UUIDs in the same objects
    std::vector<std::pair<std::size_t, std::vector<std::size_t>>> withUuids;
    std::unordered_map<std::string, std::string> labels;
    for (std::size_t i = 0; i < texts.size(); ++i) {
        std::vector<std::size_t> positions = findUuids(texts[i]);
        if (!positions.empty()) {
            for (std::size_t const pos : positions) {
                labels.emplace(texts[i].substr(pos, uuidLength), "");
            }
            withUuids.emplace_back(i, std::move(positions));
        }
    }
    for (int round = 1; round <= 5 && !labels.empty(); ++round) {
        std::unordered_map<std::string, std::vector<std::uint64_t>> uses;
        for (auto const &[index, positions] : withUuids) {
            for (std::size_t const pos : positions) {
                std::string const self = texts[index].substr(pos, uuidLength);
                uses[self].push_back(hash(replaceUuids(texts[index], positions, [&](std::string const &uuid) {
                    return uuid == self ? std::string("<self>") : '<' + labels[uuid] + '>';
                })));
            }
        }
        for (auto &[uuid, hashes] : uses) {
            std::sort(hashes.begin(), hashes.end());
            std::string text;
            for (std::uint64_t const h : hashes) {
                text += std::format("{:x} ", h);
            }
            labels[uuid] = std::format("{:x}", hash(text));
        }
    }
    for (auto const &[index, positions] : withUuids) {
        texts[index] = replaceUuids(texts[index], positions, [&](std::string const &uuid) { return '<' + labels[uuid] + '>'; });
    }
    std::sort(texts.begin(), texts.end());
    return texts;
}

ZoneSizingCache::ZoneSizingCache(EnergyPlusData &state)
{
    fs::path const &programFolder = state.dataStrGlobals->exeDirectoryPath;
    std::error_code ec;
    if (programFolder.empty() || !fs::is_directory(programFolder / "sizing_cache", ec) || !isSupported(state)) {
        return;
    }

    std::string key(formatVersion);
    key += programStamp(programFolder);
    key += std::format("{} {} {}\n", state.dataSysVars->DDOnly, state.dataSysVars->ReverseDD, state.dataSysVars->FullAnnualRun);
    for (auto const &environment : state.dataWeather->Environment) { // Saved results refer to sizing periods by number
        if (environment.KindOfEnvrn != Constant::KindOfSim::RunPeriodWeather) {
            key += environment.Title + '\n';
        }
    }
    // The location in the input, or in the weather file. It decides the density of the air.
    auto const &s_env = state.dataEnvrn;
    key += std::format(
        "{} {} {} {} {} {}\n", s_env->Latitude, s_env->Longitude, s_env->TimeZoneNumber, s_env->Elevation, s_env->StdBaroPress, s_env->StdRhoAir);
    key += readFile(state.files.inputWeatherFilePath.filePath);
    key += readFile(state.files.inStatFilePath.filePath);
    for (std::string const &text : canonicalInput(state.dataInputProcessing->inputProcessor->epJSON)) {
        key += text + '\n';
    }
    this->filePath = programFolder / "sizing_cache" / std::format("{:016x}{:016x}.bin", hash(key), hash(key, 0x9e3779b97f4a7c15ull));
    this->numMessages = countMessages(state);
}

bool ZoneSizingCache::restore(EnergyPlusData &state, int &lastMonth, int &lastDayOfMonth) const
{
    std::error_code ec;
    if (!this->active() || !fs::is_regular_file(this->filePath, ec)) {
        return false;
    }
    std::string const contents = readFile(this->filePath);
    std::string_view bytes = contents;
    std::uint64_t checksum = 0;
    if (!bytes.starts_with(formatVersion) || bytes.size() < formatVersion.size() + sizeof(checksum)) {
        return false;
    }
    bytes.remove_prefix(formatVersion.size());
    std::memcpy(&checksum, bytes.data(), sizeof(checksum));
    bytes.remove_prefix(sizeof(checksum));
    if (hash(bytes) != checksum) {
        return false; // Incomplete or damaged
    }

    // Read everything into copies, so that nothing has changed if there is a problem
    auto &s_size = state.dataSize;
    auto calcZoneSizing = s_size->CalcZoneSizing;
    auto zoneSizingByDay = s_size->ZoneSizing;
    auto calcFinalZoneSizing = s_size->CalcFinalZoneSizing;
    auto finalZoneSizing = s_size->FinalZoneSizing;
    auto calcFacilitySizing = s_size->CalcFacilitySizing;
    auto desDayWeath = s_size->DesDayWeath;

    Reader reader(bytes);
    int numDays = 0;
    int numZones = 0;
    int month = 0;
    int dayOfMonth = 0;
    int curOverallSimDay = 0;
    reader(numDays, numZones, month, dayOfMonth, curOverallSimDay);
    if (!reader.good() || numDays != desDayWeath.isize() || numZones != state.dataGlobal->NumOfZones) {
        return false;
    }
    Reader timeStepReader = reader; // To read this again when everything else has been found to be correct
    HVACGlobalsData unused;
    systemTimeStep(reader, unused);
    calcFacilitySizing.allocate(numDays);
    for (int day = 1; day <= numDays; ++day) {
        facilitySizing(reader, calcFacilitySizing(day));
        designDayWeather(reader, desDayWeath(day));
    }
    std::vector<bool> found(numZones, false);
    std::vector<HVAC::SetptType> controlTypes(numZones);
    std::vector<std::vector<Real64>> conditions(numZones);
    for (int i = 1; i <= numZones && reader.good(); ++i) {
        std::string name; // Zones may be in another order
        reader(name);
        int const zoneNum = Util::FindItemInList(name, state.dataHeatBal->Zone);
        if (zoneNum == 0 || found[zoneNum - 1]) {
            return false;
        }
        found[zoneNum - 1] = true;
        reader(controlTypes[zoneNum - 1]);
        visitZoneConditions(state, zoneNum, [&](Real64 const) { reader(conditions[zoneNum - 1].emplace_back()); });
        zoneSizing(reader, calcFinalZoneSizing(zoneNum));
        zoneSizing(reader, finalZoneSizing(zoneNum));
        for (int day = 1; day <= numDays; ++day) {
            zoneSizing(reader, calcZoneSizing(day, zoneNum));
            zoneSizing(reader, zoneSizingByDay(day, zoneNum));
        }
    }
    if (!reader.complete()) {
        return false;
    }

    s_size->CalcZoneSizing = std::move(calcZoneSizing);
    s_size->ZoneSizing = std::move(zoneSizingByDay);
    s_size->CalcFinalZoneSizing = std::move(calcFinalZoneSizing);
    s_size->FinalZoneSizing = std::move(finalZoneSizing);
    s_size->CalcFacilitySizing = std::move(calcFacilitySizing);
    s_size->DesDayWeath = std::move(desDayWeath);
    s_size->CurOverallSimDay = curOverallSimDay;
    for (int zoneNum = 1; zoneNum <= numZones; ++zoneNum) {
        state.dataHeatBalFanSys->TempControlType(zoneNum) = controlTypes[zoneNum - 1];
        auto value = conditions[zoneNum - 1].begin();
        visitZoneConditions(state, zoneNum, [&value](Real64 &condition) { condition = *value++; });
    }
    systemTimeStep(timeStepReader, *state.dataHVACGlobal);
    lastMonth = month;
    lastDayOfMonth = dayOfMonth;
    fs::last_write_time(this->filePath, fs::file_time_type::clock::now(), ec); // Keep the files that are in use
    DisplayString(state, "Using saved zone sizing results");
    return true;
}

void ZoneSizingCache::save(EnergyPlusData &state, int const lastMonth, int const lastDayOfMonth) const
{
    // Messages from the zone sizing simulations would be missing from later runs
    if (!this->active() || countMessages(state) != this->numMessages) {
        return;
    }

    auto const &s_size = state.dataSize;
    int const numDays = s_size->DesDayWeath.isize();
    Writer writer;
    writer(numDays, state.dataGlobal->NumOfZones, lastMonth, lastDayOfMonth, s_size->CurOverallSimDay);
    systemTimeStep(writer, *state.dataHVACGlobal);
    for (int day = 1; day <= numDays; ++day) {
        facilitySizing(writer, s_size->CalcFacilitySizing(day));
        designDayWeather(writer, s_size->DesDayWeath(day));
    }
    for (int zoneNum = 1; zoneNum <= state.dataGlobal->NumOfZones; ++zoneNum) {
        writer(state.dataHeatBal->Zone(zoneNum).Name);
        writer(state.dataHeatBalFanSys->TempControlType(zoneNum));
        visitZoneConditions(state, zoneNum, [&writer](Real64 const value) { writer(value); });
        zoneSizing(writer, s_size->CalcFinalZoneSizing(zoneNum));
        zoneSizing(writer, s_size->FinalZoneSizing(zoneNum));
        for (int day = 1; day <= numDays; ++day) {
            zoneSizing(writer, s_size->CalcZoneSizing(day, zoneNum));
            zoneSizing(writer, s_size->ZoneSizing(day, zoneNum));
        }
    }

    // Failing to save is not a problem for this run. Write under another name first, as other runs may use the same folder.
    std::error_code ec;
    fs::path tempPath = this->filePath;
    tempPath += std::format(".{:x}.tmp", std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream file(tempPath, std::ios::binary);
        std::uint64_t const checksum = hash(writer.bytes);
        file << formatVersion;
        file.write(reinterpret_cast<char const *>(&checksum), sizeof(checksum));
        file << writer.bytes;
        file.close();
        if (!file) {
            fs::remove(tempPath, ec);
            return;
        }
    }
    fs::rename(tempPath, this->filePath, ec);
    if (ec) {
        fs::remove(tempPath, ec);
        return;
    }

    // Delete the least recently used files if there are too many
    std::vector<std::pair<fs::file_time_type, fs::directory_entry>> files;
    std::uintmax_t total = 0;
    for (auto const &entry : fs::directory_iterator(this->filePath.parent_path(), ec)) {
        std::error_code entryError;
        if (entry.path().extension() == ".bin" && entry.is_regular_file(entryError)) {
            files.emplace_back(entry.last_write_time(entryError), entry);
            total += entry.file_size(entryError);
        }
    }
    std::sort(files.begin(), files.end(), [](auto const &a, auto const &b) { return a.first < b.first; });
    for (auto const &[time, entry] : files) {
        if (total <= maxFolderBytes || entry.path() == this->filePath) {
            break;
        }
        std::error_code entryError;
        std::uintmax_t const size = entry.file_size(entryError);
        if (fs::remove(entry.path(), entryError)) {
            total -= size;
        }
    }
}

} // namespace EnergyPlus::SizingCache
