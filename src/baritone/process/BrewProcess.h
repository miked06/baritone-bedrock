#pragma once
#include <optional>
#include <string>
#include <vector>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {
// #brew: brew potions at a registered brewing stand (blaze powder fuel +
// ingredient + up to 3 water bottles -> brewed potions in the result slots).
class BrewProcess : public Process {
public:
    using Process::Process;
    void start(BlockPos station, int fuelSlot, int ingredientSlot, int bottleSlot, int repeats);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.1; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Brewing at the registered stand"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int done() const { return done_; }
private:
    enum class Phase { Open, Fuel, FuelReceipt, Ingredient, IngredientReceipt, Bottles, BottlesReceipt,
                       WaitBrew, Take, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false, takeSent_ = false;
    std::string failure_;
    BlockPos station_{}, origin_{};
    int fuelSlot_ = 0, ingredientSlot_ = 0, repeats_ = 1, done_ = 0;
    std::vector<int> bottleQueue_;  // inventory slots holding the bottles to deposit, in order (<=3)
    int ticks_ = 0, phaseTicks_ = 0, bottleIndex_ = 0, bottleCount_ = 0, bottlesToTake_ = 0;
    int takeIndex_ = 0, takeSlot_ = -1;
    HotbarStack fuel_, ingredient_, bottle_;
    std::optional<ContainerSlot> slotFor(int kind, int index = 0) const;  // 0 fuel, 1 ingredient, 2 bottle[index]
    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; takeSent_ = false; takeSlot_ = -1; }
};
}
