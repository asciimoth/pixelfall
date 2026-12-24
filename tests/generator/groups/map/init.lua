return function(config, map, station)
  assert(utf8.sub("地形", 2) == "形" and package == nil)
  assert(next(config) == nil)
  assert(not station and type(map)=='string')
  assert(game.seed_mod('18446744073709551615', 7, 63)==1)
  assert(game.seed_mod('18446744073709551615', 2^53-1)==2047)
  assert(not pcall(game.seed_mod, 0, 2^53))
  assert(not pcall(game.seed_mod, 0, 0))
  assert(not pcall(game.seed_mod, '18446744073709551616', 7))
  assert(not pcall(game.seed_mod, 1, 7, -1))
  assert(not pcall(game.seed_mod, 1, 7, 64))
  return function(c,x,y,seed,w,h,id)
    assert(seed==game.seed_xy(map,x,y))
    if id==129 then
      assert(w==64 and h==1025*64)
      c:fill('rock',0,h-1,1,1)
      return
    end
    if id==0 then assert(w==64 and h==64) return end
    assert(w==128 and h==128)
    assert((id==1 and x==896 and y==0) or (id==2 and x==-128 and y==-64))
    c:fill('wood',63,63,2,2)
    c:stamp('stripe',63,63)
    c:paint('CV',63,64,2,1)
    assert(c:material(64,63)=='wood' and c:material(65,63)=='air')
    assert(not pcall(c.paint,c,'J?',63,64,2,1))
    assert(not pcall(c.paint,c,'J',63,64,2,1))
    assert(not pcall(c.prop,c,{image='stripe'}))
    assert(not pcall(c.prop,c,{name='b',image='stripe',foo=1}))
    c:prop{name='b',image='stripe',width=4,height=6,liquid='random',fill=10,
           pivot='bottom_center',sample='tile',layer='background'}
    assert(not pcall(c.spawn,c,'b',65,90,nil,-1))
    assert(not pcall(c.spawn,c,'b',65,90,nil,seed,'other'))
    c:spawn('b',65,90,nil,seed)
  end
end
