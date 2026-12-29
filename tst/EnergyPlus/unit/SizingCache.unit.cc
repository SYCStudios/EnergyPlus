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

// EnergyPlus::SizingCache Unit Tests

// C++ Headers
#include <string>

// Google Test Headers
#include <gtest/gtest.h>

// EnergyPlus Headers
#include <EnergyPlus/SizingCache.hh>

using namespace EnergyPlus;
using json = nlohmann::json;

namespace {

std::string uuid(char const c)
{
    return '{' + std::string(8, c) + '-' + std::string(4, c) + '-' + std::string(4, c) + '-' + std::string(4, c) + '-' + std::string(12, c) + '}';
}

// Two zones, each with an ideal loads system connected through nodes with generated names
json twoZones(std::string const &nodeA, std::string const &nodeB, int const orderA)
{
    json model;
    model["Zone"]["A"] = {{"idf_order", orderA}, {"multiplier", 1}};
    model["Zone"]["B"] = {{"idf_order", 3 - orderA}, {"multiplier", 1}};
    model["ZoneHVAC:EquipmentConnections"]["Connections A"] = {{"zone_name", "A"}, {"zone_air_inlet_node_or_nodelist_name", nodeA}};
    model["ZoneHVAC:EquipmentConnections"]["Connections B"] = {{"zone_name", "B"}, {"zone_air_inlet_node_or_nodelist_name", nodeB}};
    model["ZoneHVAC:IdealLoadsAirSystem"]["Small"] = {{"zone_supply_air_node_name", nodeA}, {"maximum_total_cooling_capacity", 100.0}};
    model["ZoneHVAC:IdealLoadsAirSystem"]["Large"] = {{"zone_supply_air_node_name", nodeB}, {"maximum_total_cooling_capacity", 900.0}};
    model["SpaceList"]["All"] = {{"spaces", json::array({{{"space_name", "A"}}, {{"space_name", "B"}}})}};
    model["BuildingSurface:Detailed"]["A wall"] = {{"zone_name", "A"}};
    model["BuildingSurface:Detailed"]["A roof"] = {{"zone_name", "A"}};
    model["BuildingSurface:Detailed"]["B wall"] = {{"zone_name", "B"}};
    model["Shading:Zone:Detailed"]["Shade"] = {{"base_surface_name", "A wall"}, {"vertex_1_x_coordinate", 1.5}};
    model["RunPeriod"]["Year"] = {{"begin_month", 1}, {"end_month", 12}};
    model["Output:Variable"]["Output:Variable 1"] = {{"variable_name", "Zone Mean Air Temperature"}};
    return model;
}

} // namespace

TEST(SizingCache, CanonicalInputIsTheSameForTheSameModel)
{
    json const model = twoZones(uuid('1'), uuid('2'), 1);
    auto const expected = SizingCache::canonicalInput(model);
    ASSERT_FALSE(expected.empty());

    // New node names, also in the other sort order, and objects in another order
    EXPECT_EQ(expected, SizingCache::canonicalInput(twoZones(uuid('a'), uuid('b'), 2)));
    EXPECT_EQ(expected, SizingCache::canonicalInput(twoZones(uuid('f'), uuid('0'), 1)));

    json changed = model;
    changed["SpaceList"]["All"]["spaces"] = json::array({{{"space_name", "B"}}, {{"space_name", "A"}}});
    changed["Shading:Zone:Detailed"]["Shade"]["base_surface_name"] = "A roof"; // same zone
    changed["RunPeriod"]["Year"]["end_month"] = 1;
    changed["RunPeriod"]["Another"] = {{"begin_month", 6}, {"end_month", 7}, {"day_of_week_for_start_day", "Monday"}};
    changed["Output:Variable"]["Output:Variable 2"] = {{"variable_name", "Zone Air Relative Humidity"}};
    changed["OutputControl:Table:Style"]["OutputControl:Table:Style 1"] = {{"column_separator", "HTML"}};
    EXPECT_EQ(expected, SizingCache::canonicalInput(changed));
}

TEST(SizingCache, CanonicalInputDiffersForOtherModels)
{
    json const model = twoZones(uuid('1'), uuid('2'), 1);
    auto const expected = SizingCache::canonicalInput(model);

    json changed = model; // Same names, but the systems now serve the other zones
    changed["ZoneHVAC:IdealLoadsAirSystem"]["Small"]["zone_supply_air_node_name"] = uuid('2');
    changed["ZoneHVAC:IdealLoadsAirSystem"]["Large"]["zone_supply_air_node_name"] = uuid('1');
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model;
    changed["Shading:Zone:Detailed"]["Shade"]["base_surface_name"] = "B wall"; // other zone
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model;
    changed["Shading:Zone:Detailed"]["Shade"]["vertex_1_x_coordinate"] = 1.5000000000000002;
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model;
    changed["Zone"]["A"]["multiplier"] = 2;
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model; // The location is then taken from the input and not from the weather file
    changed.erase("RunPeriod");
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model;
    changed["RunPeriod"]["Year"]["use_weather_file_daylight_saving_period"] = "No";
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));

    changed = model;
    changed["Output:Diagnostics"]["Output:Diagnostics 1"] = {{"key", "DoNotMirrorDetachedShading"}}; // affects shading
    EXPECT_NE(expected, SizingCache::canonicalInput(changed));
}
