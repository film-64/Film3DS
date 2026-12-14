/* Stopped sensor only. Optional audit failures remain visible in local evidence. */
static bool pair_audit(Probe *p,const char *side)
{
    FilmCamera *c=&p->cam;
    REQUIRE(!c->streaming && c->dma_safe && !c->preview_event && p->reg.register_handle);
    char saved[sizeof p->stage];
    strcpy(saved,p->stage);
    snprintf(p->stage,sizeof p->stage,"%.24s_%s",saved,side);
    uint16_t value=0;
    for(unsigned a=0xa332;a<=0xa347;a++) read_reg(p,a,&value);
    for(unsigned a=0xab3c;a<=0xab61;a++) read_reg(p,a,&value);
    for(unsigned a=0x3604;a<=0x363e;a+=2) read_reg(p,a,&value);
    read_reg(p,0x3210,&value);
    read_reg(p,0x32c0,&value);
    read_reg(p,0x32c2,&value);
    read_reg(p,0xa353,&value);
    read_reg(p,0xa354,&value);
    read_reg(p,0x2332,&value);
    strcpy(p->stage,saved);
    return !ferror(p->regs);
}

/* Compare the standard CAMU response with the existing cam:c session.
 * 0x32 is a read. Never interpret a failed or truncated response. */
static bool pair_factory(Probe *p)
{
    REQUIRE(p->reg.register_handle && !p->cam.streaming && p->cam.dma_safe);
    _Static_assert(sizeof(CAMU_ImageQualityCalibrationData)<=24,"unexpected calibration layout");
    u32 *buf=getThreadCommandBuffer();
    memset(buf,0,8*sizeof *buf);
    buf[0]=0x00320000;
    Result rc=svcSendSyncRequest(p->reg.register_handle);
    u32 reply[8];
    memcpy(reply,buf,sizeof reply);
    if(R_FAILED(rc)||reply[0]!=0x003201c0||R_FAILED((Result)reply[1])){
        fprintf(p->log,"factory_c unavailable transport=%08lx header=%08lx rc=%08lx\n",
                (unsigned long)rc,(unsigned long)reply[0],(unsigned long)reply[1]);
    }else{
        CAMU_ImageQualityCalibrationData q;
        memcpy(&q,reply+2,sizeof q);
        fprintf(p->log,"factory_c AE %d CCM %d %d %d pos %d R %u %u %u L %u %u %u\n",
            q.aeBaseTarget,q.kRL,q.kGL,q.kBL,q.ccmPosition,q.awbCcmL9Right,
            q.awbCcmL10Right,q.awbX0Right,q.awbCcmL9Left,q.awbCcmL10Left,q.awbX0Left);
    }
    return !ferror(p->log);
}
