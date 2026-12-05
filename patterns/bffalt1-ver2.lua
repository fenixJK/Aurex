-- Dully176's Setup v3 Tad Alt 1 Blue Flower pattern, for its custom arrival point.
local steps = {}
return {
    configure = function()
        steps = {}
        local function walk(tiles, direction)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, tool = true}
        end
        for row = 1, 3 do
            walk(1.5, 'forward')
            walk(15, 'left')
            walk(1.5, 'forward')
            walk(15, 'right')
        end
        walk(7, 'right')
        walk(20, 'backward')
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
