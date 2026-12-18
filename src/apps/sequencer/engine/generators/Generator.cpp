#include "Generator.h"

#include "EuclideanGenerator.h"
#include "RandomGenerator.h"
#include "RangeRandomGenerator.h"

#include "core/utils/Container.h"

static Container<EuclideanGenerator, RandomGenerator, RangeRandomGenerator> generatorContainer;
static EuclideanGenerator::Params euclideanParams;
static RandomGenerator::Params randomParams;
static RangeRandomGenerator::Params rangeRandomParams;

static void initLayer(SequenceBuilder &builder) {
    builder.clearLayer();
}

Generator *Generator::execute(Generator::Mode mode, SequenceBuilder &builder, std::bitset<CONFIG_STEP_COUNT> &selected,
                              const Scale *scale, int rootNote) {
    switch (mode) {
    case Mode::InitLayer:
        initLayer(builder);
        return nullptr;
    case Mode::Euclidean:
        return generatorContainer.create<EuclideanGenerator>(builder, euclideanParams);
    case Mode::Random:
        return generatorContainer.create<RandomGenerator>(builder, randomParams, selected);
    case Mode::RangeRandom:
        if (!scale) {
            return nullptr;
        }
        return generatorContainer.create<RangeRandomGenerator>(builder, rangeRandomParams, selected, *scale, rootNote);
    case Mode::Last:
        break;
    }

    return nullptr;
}
