-- Each sprite doubles as its breakable mask. Use the background for rooted
-- scenery so narrow tunnels and the exits from the Mint stay passable.
local function sprite(rows, material, loose)
    local image = game.image(game.texture_rows(rows, "."))
    return game.prop {
        image=image, mask=image, material=material, pivot="bottom_center",
        layer=loose and "foreground" or "background",
        anchor=loose and "none" or "bottom",
    }
end

return function(layers)
    local fern = sprite({
        "......J......",
        "..J...fg...J.",
        "..fg..fg..fg.",
        "...fg.Vg.Vg..",
        "g..Vg.Vg.V..g",
        ".fg.VgVgV.gv.",
        "..fg.VfVVgv..",
        "...VgVffVv...",
        ".....vvv.....",
    }, "wood")
    local caps = sprite({
        "....JJJJ.....",
        "...JCCffJ....",
        "..JCJffVfJ...",
        ".JCCfffVffJ..",
        ".fVVVVVVVVf..",
        "....VJfV.....",
        ".....Jf..JJ..",
        "..JJ.Jf.JCCf.",
        ".JCCfJf.VVVVf",
        "fVVVVJf...J..",
        "...V.Jf..fV..",
        "....VVffVv...",
    }, "wood")
    local chest = sprite({
        "..hhhhhhhhhh..",
        ".GwwwwbbwwwwG.",
        "bGwwwwwwwwwwGb",
        "bGwwwwwwwwwwGb",
        "GGGGGGhhGGGGGG",
        "BGBBBGYYGBBBGB",
        "bGwwwG##GwwwGb",
        "wGwwwbGGbwwwGw",
        "wGwwwwwwwwwwGw",
        "BGbbbbbbbbbbGB",
        "BBBBBBBBBBBBBB",
    }, "wood")
    local quartz = sprite({
        ".......S.....",
        "......SCS....",
        ".....SCCMD...",
        ".....SCMMD...",
        ".....SCMMD...",
        ".S...SCMMD...",
        "SSM..SCMMD.S.",
        ".SCM.SCMMDSSM",
        ".SCMMSCMMSCM.",
        "..SCMDCMSCM..",
        "..MSMDMMSMD..",
        "...MDMDMMD...",
        "....DDDDD....",
    }, "rock")
    local cart = sprite({
        "......Y..G......",
        "...a.GGhGoha....",
        "..GohoooaooGh...",
        "mllllllllllllllm",
        ".DwwGwwwwwwGwwD.",
        ".DbbGbbbbbbGbbD.",
        "..DwGwwwwwwGwD..",
        "..DmGmmmmmmGmD..",
        "..DDDDDDDDDDDD..",
        "...mm......mm...",
        "..mllm....mllm..",
        "...mm......mm...",
    }, "rock", true)

    local function place(prop, seed, chance, x, y, width, height)
        layers[#layers+1] = {kind="scatter", prop=prop, seed=seed, chance=chance,
                             x=x, y=y, width=width, height=height}
    end
    place(fern, 90, 62, nil, 570, nil, 112)
    place(caps, 91, 95, nil, 690, nil, 174)
    place(caps, 92, 65, -1024, 864, 832, 165)
    place(caps, 93, 65, 960, 864, nil, 338)
    place(chest, 94, 22, -192, 864, 1152, 384)
    place(quartz, 95, 76, -2147483648, 1040, 2147483648)
    place(cart, 96, 48, 768, 1440, 576, 174)
end
