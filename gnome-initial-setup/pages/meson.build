pages = [
   'account',
   'language',
   'keyboard',
   'network',
   'timezone',
   'privacy',
   'password',
   'software',
   'summary',
   'welcome',
]

if have_mobile_network
  pages += 'mobile-network'
endif

if libmalcontent_dep.found() and libmalcontent_ui_dep.found()
  pages += 'parental-controls'
endif

foreach page: pages
    subdir (page)
endforeach
