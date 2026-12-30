-- A striped sun setting over the observatory.
return function(f, ui)
    local w,h = f.width,f.height
    for i=0,15 do
        local y = math.floor(h*i/16)
        ui.rect(0,y,w,math.ceil(h/16),0x211637+i*0x060102)
    end
    for i=1,95 do
        ui.rect((i*197)%w,(i*i*71)%h,2,1,0xfab797)
    end
    local cx,cy = math.floor(w/2),math.floor(h/2)
    for dy=-158,158 do
        local dx = math.floor(math.sqrt(158*158-dy*dy))
        if dx>0 and (dy<0 or dy%10<6) then
            ui.rect(cx-dx,cy+dy,dx*2,1,dy<0 and 0xffbd63 or 0xff7055)
        end
    end
    for i=0,math.floor(w/14) do
        local height = 18+(i*31)%67
        ui.rect(i*14,h-height,14,height,0x1a1532)
        for j=5,height-6,8 do
            ui.rect(i*14+4,h-height+j,4,2,0xb35972)
        end
    end
end
