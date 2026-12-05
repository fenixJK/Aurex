-- Dully176's Setup v3 Tad Alt 1 Bamboo pattern, for its custom arrival point.
local steps = {}
return {
    configure = function()
        steps = {}
        local function walk(tiles, direction, settle)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, tool = true, settle_ms = settle or 0}
        end
        walk(2, 'forward')
        walk(17, 'left')
        walk(11, 'backward')
        walk(1, 'forward')
        walk(3.5, 'right')
        walk(14, 'backward', 100)
        for row = 1, 4 do
            walk(row == 1 and 13 or 12, 'right')
            walk(2.25, 'forward')
            walk(12, 'left')
            if row < 4 then walk(2.25, 'forward') end
        end
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
