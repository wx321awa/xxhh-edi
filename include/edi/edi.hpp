// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Convenience umbrella for the xxhh_edi contract. Header-only; including this
// file must not pull in any Endstone SDK header or implementation file.

#pragma once

#include "edi/version.h"

#include "edi/core/clock.h"
#include "edi/core/command.h"
#include "edi/core/config.h"
#include "edi/core/contract.h"
#include "edi/core/database.h"
#include "edi/core/event.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/module.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

#include "edi/modules/economy/economy_service.h"
#include "edi/modules/home/home_service.h"
#include "edi/modules/menu/menu_service.h"
#include "edi/modules/shop/shop_service.h"
#include "edi/modules/suicide/suicide_service.h"
#include "edi/modules/teleport/teleport_service.h"