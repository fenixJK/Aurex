-- Dully176's Setup v3 main Bamboo pattern. Wall pushes use fixed distances.
local steps = {}
return {
    configure = function()
        steps = {}
        local function walk(tiles, direction, settle)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, tool = true, settle_ms = settle or 30}
        end
        for pass = 1, 4 do
            walk(2.75, 'left')
            walk(1.55, 'forward')
            walk(13, 'right', 0)
            walk(3.5, 'left', 0)
            walk(1.5, 'forward')
            for row = 1, 2 do
                walk(6, 'left')
                walk(1.5, 'backward')
                walk(6, 'right')
                walk(1.5, 'backward')
            end
            walk(6, 'left')
            if pass == 2 then
                walk(6, 'backward', 0)
                walk(3, 'forward', 0)
            end
            walk(1.5, 'forward')
            walk(6, 'right')
            walk(1.5, 'forward')
            walk(2.75, 'left')
        end
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
