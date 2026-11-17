# Install application artwork through the icon theme so user overrides still work.
set(application_icon "io.github.phobosk.Windows2Tray")
foreach(size IN ITEMS 16 22 24 32 48 64 128 256 512)
    foreach(scale IN ITEMS 1 2)
        set(directory "${size}x${size}")
        if(scale EQUAL 2)
            string(APPEND directory "@2")
        endif()
        foreach(icon IN ITEMS "${application_icon}"
                "${application_icon}-monochrome-light" "${application_icon}-monochrome-dark")
            install(FILES "icons/hicolor/${directory}/apps/${icon}.png"
                DESTINATION "${KDE_INSTALL_ICONDIR}/hicolor/${directory}/apps")
        endforeach()
    endforeach()
endforeach()

if(BUILD_PLUGIN)
    install(FILES io.github.phobosk.Windows2Tray.desktop DESTINATION ${KDE_INSTALL_APPDIR})
endif()
