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

// EnergyPlus::SurfaceRayBVH and beam-to-diffuse solar reflection Unit Tests

// Google Test Headers
#include <gtest/gtest.h>

// EnergyPlus Headers
#include "Fixtures/EnergyPlusFixture.hh"
#include <EnergyPlus/Data/EnergyPlusData.hh>
#include <EnergyPlus/DataEnvironment.hh>
#include <EnergyPlus/DataHeatBalance.hh>
#include <EnergyPlus/DataSurfaces.hh>
#include <EnergyPlus/PierceSurface.hh>
#include <EnergyPlus/SolarReflectionManager.hh>
#include <EnergyPlus/SurfaceRayBVH.hh>

// C++ Headers
#include <cmath>
#include <numeric>
#include <random>

using namespace EnergyPlus;
using namespace EnergyPlus::DataSurfaces;
using DataVectorTypes::Vector;

namespace {

bool bruteForce(EPVector<SurfaceData> const &surfaces, Vector const &origin, Vector const &dir, int const skip)
{
    Vector hitPt;
    for (int i = 1; i <= (int)surfaces.size(); ++i) {
        if (i != skip && PierceSurface(surfaces(i), origin, dir, hitPt)) {
            return true;
        }
    }
    return false;
}

bool withBVH(SurfaceRayBVH const &bvh, EPVector<SurfaceData> const &surfaces, Vector const &origin, Vector const &dir, int const skip)
{
    return bvh.anyHit(origin, dir, [&](int const i) {
        Vector hitPt;
        return i != skip && PierceSurface(surfaces(i), origin, dir, hitPt);
    });
}

} // namespace

TEST_F(EnergyPlusFixture, SurfaceRayBVH_Empty)
{
    EPVector<SurfaceData> surfaces;
    SurfaceRayBVH bvh;
    auto const always = [](int) { return true; };
    EXPECT_FALSE(bvh.anyHit(Vector(0, 0, 0), Vector(0, 0, 1), always));
    bvh.build(surfaces, {});
    EXPECT_FALSE(bvh.anyHit(Vector(0, 0, 0), Vector(0, 0, 1), always));
}

TEST_F(EnergyPlusFixture, SurfaceRayBVH_MatchesTestingEverySurface)
{
    std::mt19937 gen(12345);
    std::uniform_real_distribution<Real64> pos(-30.0, 30.0);
    std::uniform_real_distribution<Real64> unit(-1.0, 1.0);

    // Mix of triangles, rectangles in any orientation, axis-aligned rectangles, nonconvex and slightly nonplanar surfaces
    int constexpr numSurfaces = 300;
    EPVector<SurfaceData> surfaces;
    surfaces.allocate(numSurfaces);
    for (int i = 1; i <= numSurfaces; ++i) {
        Vector const c(pos(gen), pos(gen), pos(gen));
        Vector a(unit(gen), unit(gen), unit(gen));
        a.normalize();
        Vector b = cross(a, Vector(unit(gen), unit(gen), unit(gen)));
        b.normalize();
        auto &surface = surfaces(i);
        switch (i % 5) {
        case 0:
            surface.Vertex.dimension(3);
            surface.Vertex = {c, c + 3.0 * a, c + 2.0 * b};
            surface.Shape = SurfaceShape::Triangle;
            break;
        case 1:
            surface.Vertex.dimension(4);
            surface.Vertex = {c, c + 4.0 * a, c + 4.0 * a + 2.0 * b, c + 2.0 * b};
            surface.Shape = SurfaceShape::Rectangle;
            break;
        case 2:
            surface.Vertex.dimension(4);
            surface.Vertex = {c, c + Vector(4, 0, 0), c + Vector(4, 0, 3), c + Vector(0, 0, 3)};
            surface.Shape = SurfaceShape::Rectangle;
            break;
        case 3: // L shape
            surface.Vertex.dimension(6);
            surface.Vertex = {c, c + 4.0 * a, c + 4.0 * a + b, c + a + b, c + a + 4.0 * b, c + 4.0 * b};
            surface.Shape = SurfaceShape::Polygonal;
            break;
        default: // Warped quadrilateral
            surface.Vertex.dimension(4);
            surface.Vertex = {c, c + 4.0 * a, c + 4.1 * a + 3.0 * b + 0.05 * cross(a, b), c + 3.0 * b};
            surface.Shape = SurfaceShape::Quadrilateral;
        }
        surface.set_computed_geometry();
    }

    std::vector<int> all(numSurfaces);
    std::iota(all.begin(), all.end(), 1);
    SurfaceRayBVH bvh;
    bvh.build(surfaces, all);

    int hits = 0;
    int misses = 0;
    int constexpr numRays = 20000;
    for (int r = 0; r < numRays; ++r) {
        Vector origin(pos(gen), pos(gen), pos(gen));
        Vector dir(unit(gen), unit(gen), unit(gen));
        int skip = 0;
        if (r % 4 == 1) { // Axis-aligned directions have zero components
            dir = Vector(r % 3 == 0, r % 3 == 1, r % 3 == 2);
        } else if (r % 4 == 2) { // Start on a surface, as reflection rays do
            skip = 1 + r % numSurfaces;
            origin = surfaces(skip).Vertex(1);
        } else if (r % 4 == 3) { // Aim exactly at a corner
            dir = surfaces(1 + r % numSurfaces).Vertex(2) - origin;
        }
        dir.normalize();
        bool const expected = bruteForce(surfaces, origin, dir, skip);
        ASSERT_EQ(expected, withBVH(bvh, surfaces, origin, dir, skip)) << "ray " << r;
        ++(expected ? hits : misses);
    }
    // Make sure that both outcomes were really exercised
    EXPECT_GT(hits, numRays / 20);
    EXPECT_GT(misses, numRays / 20);
}

TEST_F(EnergyPlusFixture, SolarReflectionManager_BeamDiffuseResultsAreReused)
{
    // Receiving surface with a single ray that hits the ground, and a wall that can block the sun
    state->dataSurface->TotSurfaces = 2;
    state->dataSurface->MaxRecPts = 1;
    state->dataSurface->Surface.allocate(2);
    state->dataSurface->Surface(1).CosTilt = -1.0;
    auto &wall = state->dataSurface->Surface(2);
    wall.Vertex.dimension(4);
    wall.Vertex = {Vector(5, -50, 0), Vector(5, 50, 0), Vector(5, 50, 10), Vector(5, -50, 10)};
    wall.Shape = SurfaceShape::Rectangle;
    wall.set_computed_geometry();
    state->dataSurface->SurfDaylightingShelfInd.dimension(2, 0);
    state->dataSurface->SurfSunCosHourly.dimension(24, Vector(0, 0, 1));
    state->dataSurface->SurfReflFacBmToDiffSolObs.dimension(24, 2, 0.0);
    state->dataSurface->SurfReflFacBmToDiffSolGnd.dimension(24, 2, 0.0);
    state->dataHeatBal->SurfSunlitFrac.dimension(24, 1, 2, 1.0);

    auto &refl = *state->dataSolarReflectionManager;
    refl.TotSolReflRecSurf = 1;
    refl.SolReflRecSurf.allocate(1);
    auto &rec = refl.SolReflRecSurf(1);
    rec.SurfNum = 1;
    rec.NumRecPts = 1;
    rec.NumReflRays = 1;
    rec.CosIncAngRay.dimension(1, 1.0);
    rec.dOmegaRay.dimension(1, 1.0);
    rec.HitPt.dimension(1, 1, Vector(0, 0, 0));
    rec.HitPtSurfNum.dimension(1, 1, -1);
    rec.HitPtSolRefl.dimension(1, 1, 0.2);
    rec.HitPtNormVec.dimension(1, 1, Vector(0, 0, 1));
    refl.beamObstructions.build(state->dataSurface->Surface, {2});

    Vector const overhead(0, 0, 1);
    Vector const behindWall(std::sqrt(0.5), 0, std::sqrt(0.5));
    Real64 const lit = 1.0 / Constant::Pi;
    auto &gnd = state->dataSurface->SurfReflFacBmToDiffSolGnd(12, 1);
    auto calc = [&](Vector const &sun) {
        state->dataSurface->SurfSunCosHourly(12) = sun;
        gnd = -1.0;
        SolarReflectionManager::FigureBeamSolDiffuseReflFactors(*state, 12);
        return gnd;
    };

    EXPECT_DOUBLE_EQ(lit, calc(overhead));
    EXPECT_DOUBLE_EQ(0.0, calc(behindWall));
    EXPECT_DOUBLE_EQ(lit, calc(overhead));

    // Repeated inputs reuse the stored result: change the stored value to show where the answer comes from
    refl.beamDiffuseResults[11].gnd[0] = 0.123;
    EXPECT_DOUBLE_EQ(0.123, calc(overhead));

    // Same sun position but different surfaces sunlit: must be calculated again
    state->dataHeatBal->SurfSunlitFrac(12, 1, 2) = 0.0;
    EXPECT_DOUBLE_EQ(lit, calc(overhead));

    // Different sun position: must be calculated again
    refl.beamDiffuseResults[11].gnd[0] = 0.123;
    EXPECT_DOUBLE_EQ(0.0, calc(behindWall));
}
