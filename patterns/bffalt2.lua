-- Dully176's Setup v3 Tad Alt 2 Blue Flower pattern, for its custom arrival point.
local steps = {}
return {
    configure = function()
        steps = {}
        local function walk(tiles, direction, settle)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, tool = true, settle_ms = settle or 30}
        end
        walk(3.5, 'right')
        walk(11, 'forward', 130)
        for row = 1, 4 do
            walk(14, 'right')
            walk(row == 4 and 4 or 1.5, 'backward')
            walk(13, 'left')
            if row < 4 then walk(1.75, 'backward') end
        end
        walk(17, 'left')
        walk(10, 'forward')
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
